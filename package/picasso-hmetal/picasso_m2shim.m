/*
 * picasso_m2shim: NativeAdrenoMetal dispatcher shim for Picasso.
 * Routes allowlisted processes (hmetal.clients, e.g. backboardd) to HakiosMetal.bundle
 * with a global kill switch (hmetal.off) and 3-in-120s crash-trip fallback to NativeAdrenoMetal.real.
 * Uses per-process sandbox-writable _CS_DARWIN_USER_TEMP_DIR / _CS_DARWIN_USER_CACHE_DIR.
 */
#import <CoreFoundation/CoreFoundation.h>
#import <Foundation/Foundation.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <CoreGraphics/CoreGraphics.h>

#include <dlfcn.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#define HM_BUNDLE   "/System/Library/Extensions/HakiosMetal.bundle"
#define M2_REAL     "/System/Library/Extensions/NativeAdrenoMetal.bundle/NativeAdrenoMetal.real"
#define HM_CLIENTS  "/System/Library/Extensions/hmetal.clients"
#define HM_OFF      "/System/Library/Extensions/hmetal.off"
#define HM_ENV      "/System/Library/Extensions/hmetal.env"
#define BBD_FALLBACK_DIR "/private/var/mobile/Library/Caches/com.apple.backboardd"
#define SB_FALLBACK_DIR  "/private/var/mobile/Library/Caches/com.apple.SpringBoard"

#define TRIP_STARTS 3
#define TRIP_WINDOW 120

static char g_prog[64] = "?";
static char g_key[64] = "0:0";
static char g_dir[PATH_MAX] = "";
static char g_cache_dir[PATH_MAX] = "";
static char g_shim_log[PATH_MAX] = "";
static char g_starts[PATH_MAX] = "";
static char g_tripped[PATH_MAX] = "";
static char g_crash_log[PATH_MAX] = "";
static bool g_started_hm = false;

static void ensure_dir(const char *path) {
    if (path && path[0] && mkdir(path, 0755) != 0 && errno != EEXIST) {
        /* ignore */
    }
}

static bool can_log_here(void) {
    return strcmp(g_prog, "backboardd") == 0 || strcmp(g_prog, "SpringBoard") == 0;
}

static void init_dirs(void) {
    char tmp[PATH_MAX] = "";
    char cache[PATH_MAX] = "";
    size_t n = confstr(_CS_DARWIN_USER_TEMP_DIR, tmp, sizeof(tmp));
    if (n == 0 || n >= sizeof(tmp) || tmp[0] == '\0') {
        snprintf(tmp, sizeof(tmp), "%s",
                 strcmp(g_prog, "backboardd") == 0 ? BBD_FALLBACK_DIR : "/tmp");
    }
    n = confstr(_CS_DARWIN_USER_CACHE_DIR, cache, sizeof(cache));
    if (n == 0 || n >= sizeof(cache) || cache[0] == '\0') {
        snprintf(cache, sizeof(cache), "%s", tmp);
    }

    /* Strip trailing slashes */
    size_t tl = strlen(tmp);
    while (tl > 1 && tmp[tl - 1] == '/') tmp[--tl] = '\0';
    size_t cl = strlen(cache);
    while (cl > 1 && cache[cl - 1] == '/') cache[--cl] = '\0';

    snprintf(g_dir, sizeof(g_dir), "%s/hmetal", tmp);
    ensure_dir(g_dir);
    if (access(g_dir, W_OK) != 0 && strcmp(g_prog, "backboardd") == 0) {
        snprintf(g_dir, sizeof(g_dir), "%s/hmetal", BBD_FALLBACK_DIR);
        ensure_dir(g_dir);
    }

    const char *persist_base = NULL;
    if (strcmp(g_prog, "backboardd") == 0) {
        persist_base = BBD_FALLBACK_DIR;
    } else if (strcmp(g_prog, "SpringBoard") == 0) {
        persist_base = SB_FALLBACK_DIR;
    }

    if (persist_base != NULL) {
        ensure_dir(persist_base);
        snprintf(g_cache_dir, sizeof(g_cache_dir), "%s/hakios-metal-cache", persist_base);
        ensure_dir(g_cache_dir);
    }
    if (g_cache_dir[0] == '\0' || access(g_cache_dir, W_OK) != 0) {
        snprintf(g_cache_dir, sizeof(g_cache_dir), "%s/hakios-metal-cache", cache);
        ensure_dir(g_cache_dir);
    }

    snprintf(g_shim_log, sizeof(g_shim_log), "%s/shim.log", g_dir);
    snprintf(g_starts, sizeof(g_starts), "%s/starts", g_dir);
    snprintf(g_tripped, sizeof(g_tripped), "%s/tripped", g_dir);
    snprintf(g_crash_log, sizeof(g_crash_log), "%s/crash.log", g_dir);
}

static void shim_log(const char *fmt, ...) {
    if (!can_log_here()) return;
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    syslog(LOG_NOTICE, "picasso-m2shim[%d %s]: %s", (int)getpid(), g_prog, msg);

    ensure_dir(g_dir);
    FILE *f = fopen(g_shim_log, "a");
    if (f) {
        time_t now = time(NULL);
        struct tm tm_now;
        localtime_r(&now, &tm_now);
        char tbuf[32];
        strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M:%S", &tm_now);
        fprintf(f, "[%s] [%d %s] %s\n", tbuf, (int)getpid(), g_prog, msg);
        fclose(f);
    }
}

static char g_altstack[65536];

static void crash_signal_handler(int sig, siginfo_t *info, void *uap) {
    (void)uap;
    int fd = open(g_crash_log, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        char hdr[192];
        int n = snprintf(hdr, sizeof(hdr), "\n=== SIGNAL %d code=%d addr=%p pid=%d (%s) ===\n",
                         sig, info ? info->si_code : 0, info ? info->si_addr : NULL, (int)getpid(), g_prog);
        if (n > 0) (void)write(fd, hdr, (size_t)n);
        void *frames[48];
        int nframes = backtrace(frames, 48);
        backtrace_symbols_fd(frames, nframes, fd);
        close(fd);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

static void uncaught_exception_handler(NSException *ex) {
    FILE *f = fopen(g_crash_log, "a");
    if (f) {
        fprintf(f, "\n=== NSException pid=%d (%s): %s: %s ===\n",
                (int)getpid(), g_prog,
                [[ex name] UTF8String], [[ex reason] UTF8String]);
        for (NSString *s in [ex callStackSymbols]) {
            fprintf(f, "  %s\n", [s UTF8String]);
        }
        fclose(f);
    }
}

static void install_crash_handlers(void) {
    stack_t ss;
    ss.ss_sp = g_altstack;
    ss.ss_size = sizeof(g_altstack);
    ss.ss_flags = 0;
    sigaltstack(&ss, NULL);

    NSSetUncaughtExceptionHandler(&uncaught_exception_handler);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_signal_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGABRT, &sa, NULL);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
    sigaction(SIGILL, &sa, NULL);
    sigaction(SIGTRAP, &sa, NULL);
}

static bool file_has_proc(const char *path, const char *prog) {
    FILE *f = fopen(path, "r");
    if (!f) return false;
    char line[256];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\r' || *p == '\0') continue;
        size_t len = strcspn(p, " \t\r\n");
        if (len == 0) continue;
        p[len] = '\0';
        if (strcmp(p, "*") == 0 || strcmp(p, prog) == 0) {
            found = true;
            break;
        }
    }
    fclose(f);
    return found;
}

static void compute_bundle_key(void) {
    struct stat st;
    if (stat(HM_BUNDLE "/HakiosMetal", &st) == 0) {
        snprintf(g_key, sizeof(g_key), "%lld:%lld", (long long)st.st_mtime, (long long)st.st_size);
    } else {
        snprintf(g_key, sizeof(g_key), "missing");
    }
}

static bool is_tripped_for_key(void) {
    FILE *f = fopen(g_tripped, "r");
    if (!f) return false;
    char buf[128] = {};
    if (fgets(buf, sizeof(buf), f)) {
        buf[strcspn(buf, "\r\n")] = '\0';
    }
    fclose(f);
    return strcmp(buf, g_key) == 0;
}

static void on_clean_exit(void) {
    if (!g_started_hm) return;
    FILE *f = fopen(g_starts, "a");
    if (f) {
        fprintf(f, "x %d\n", (int)getpid());
        fclose(f);
    }
}

static bool check_and_record_trip(void) {
    time_t now = time(NULL);
    FILE *f = fopen(g_starts, "r");
    long unclean_recent = 0;
    if (f) {
        pid_t clean_pids[256];
        int n_clean = 0;
        typedef struct { long ts; pid_t pid; } StartRec;
        StartRec starts[256];
        int n_starts = 0;
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (line[0] == 'x' && line[1] == ' ') {
                pid_t p = (pid_t)strtol(line + 2, NULL, 10);
                if (n_clean < 256) clean_pids[n_clean++] = p;
            } else {
                long ts = 0;
                long pid = 0;
                char key[64] = {};
                if (sscanf(line, "%ld %ld %63s", &ts, &pid, key) == 3) {
                    if (strcmp(key, g_key) == 0 && (now - ts) <= TRIP_WINDOW) {
                        if (n_starts < 256) starts[n_starts++] = (StartRec){ts, (pid_t)pid};
                    }
                }
            }
        }
        fclose(f);
        for (int i = 0; i < n_starts; i++) {
            bool clean = false;
            for (int j = 0; j < n_clean; j++) {
                if (clean_pids[j] == starts[i].pid) { clean = true; break; }
            }
            if (!clean) unclean_recent++;
        }
    }

    if (unclean_recent >= TRIP_STARTS - 1) {
        FILE *tf = fopen(g_tripped, "w");
        if (tf) {
            fprintf(tf, "%s\n", g_key);
            fclose(tf);
        }
        shim_log("TRIP %s -> NativeAdrenoMetal.real (%ld unclean starts in %ds, key %s)",
                 g_prog, unclean_recent + 1, TRIP_WINDOW, g_key);
        return true;
    }

    FILE *sf = fopen(g_starts, "a");
    if (sf) {
        fprintf(sf, "%ld %d %s\n", (long)now, (int)getpid(), g_key);
        fclose(sf);
    }
    g_started_hm = true;
    atexit(on_clean_exit);
    return false;
}

static bool shim_wants_hm(const char *prog, const char **why) {
    struct stat off_st;
    if (stat(HM_OFF, &off_st) == 0 && off_st.st_nlink > 0) {
        *why = "hmetal.off";
        return false;
    }
    if (!file_has_proc(HM_CLIENTS, prog)) {
        *why = "not in hmetal.clients";
        return false;
    }
    compute_bundle_key();
    if (strcmp(g_key, "missing") == 0) {
        *why = "HakiosMetal.bundle missing";
        return false;
    }
    if (is_tripped_for_key()) {
        *why = "crash-tripped";
        return false;
    }
    if (check_and_record_trip()) {
        *why = "TRIP -> NativeAdrenoMetal.real";
        return false;
    }
    *why = "hmetal.clients";
    return true;
}

static void shim_apply_env_file(bool is_bbd) {
    struct stat st;
    if (stat(HM_ENV, &st) != 0 || st.st_nlink == 0) return;
    FILE *f = fopen(HM_ENV, "r");
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0' || *p == '#') continue;
        char *eq = strchr(p, '=');
        if (!eq) continue;
        char *colon = strchr(p, ':');
        char *key = p;
        if (colon && colon < eq) {
            *colon = '\0';
            if (strcmp(p, "*") != 0 && strcmp(p, g_prog) != 0) continue;
            key = colon + 1;
        } else if (!is_bbd) {
            continue;
        }
        if (strncmp(key, "HM_", 3) != 0 && strncmp(key, "HAKIOS_METAL_", 13) != 0) continue;
        *eq = '\0';
        setenv(key, eq + 1, 1);
        shim_log("env: %s=%s", key, eq + 1);
    }
    fclose(f);
}


static void shim_prepare_hm(void) {
    ensure_dir(g_dir);
    ensure_dir(g_cache_dir);

    bool is_bbd = strcmp(g_prog, "backboardd") == 0;
    char logpath[PATH_MAX];
    if (is_bbd) {
        snprintf(logpath, sizeof(logpath), "%s/bbd.log", g_dir);
    } else {
        snprintf(logpath, sizeof(logpath), "%s/%s.log", g_dir, g_prog);
    }
    setenv("HAKIOS_METAL_LOG", logpath, 1);
    setenv("HAKIOS_METAL_CACHE", g_cache_dir, 1);
    setenv("HM_XR10", "0", 1);
    setenv("HM_TRACE", "0", 1);
    setenv("HM_BLEND_OPT", "1", 1);
    setenv("CA_DISABLE_FRAMEBUFFER_COMPRESSION", "1", 1);
    if (!is_bbd) {
        setenv("HAKIOS_METAL_ALL", "1", 1);
        setenv("HM_PREWARM", "0", 1);
        if (strcmp(g_prog, "SpringBoard") == 0) {
            install_crash_handlers();
        }
    } else {
        setenv("HAKIOS_METAL_CA_PICK", "exact", 1);
        setenv("HM_CB_PAD", "2", 1);
        setenv("HM_GMEM", "auto", 1);
        setenv("HM_UBWC_RT", "0", 1);
        setenv("HM_DEADFILL", "2", 1);
        setenv("HM_CULL", "2", 1);
        setenv("HM_NOUC", "1", 1);
        setenv("HM_POOL_KEEP_MB", "16", 1);
        setenv("HM_RT_CACHE", "48", 1);
        setenv("HM_RT_PREWARM", "10976x2", 1);
        setenv("HM_FLUSH_AFTER", "lazy", 1);
        setenv("HM_FLUSH_AFTER_SURF", "1080x2400", 1);
        setenv("HM_DEFER", "1", 1);
        setenv("HM_SPEC_ASYNC", "0", 1);
        install_crash_handlers();
    }
    shim_apply_env_file(is_bbd);

    CFPreferencesSetAppValue(CFSTR("CAEnableDeepFramebuffer"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
    CFPreferencesSetAppValue(CFSTR("CAEnableFramebufferCompression"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
    CFPreferencesSetAppValue(CFSTR("CAEnableIOSurfaceCompression"), kCFBooleanFalse, kCFPreferencesCurrentApplication);
    CFPreferencesAppSynchronize(kCFPreferencesCurrentApplication);
}

@interface _MTLDevice : NSObject
@end

@interface NativeAdrenoMetalDevice : _MTLDevice
- (id)initWithAcceleratorPort:(mach_port_t)port;
@end

@implementation NativeAdrenoMetalDevice
- (id)initWithAcceleratorPort:(mach_port_t)port {
    const char *prog = getprogname();
    snprintf(g_prog, sizeof(g_prog), "%s", prog ? prog : "?");
    init_dirs();

    const char *why = "";
    id device = nil;

    if (shim_wants_hm(g_prog, &why)) {
        shim_prepare_hm();
        NSBundle *b = [NSBundle bundleWithPath:@HM_BUNDLE];
        NSError *err = nil;
        if (b != nil && [b loadAndReturnError:&err]) {
            Class cls = NSClassFromString(@"HakiosMetalDevice");
            if (cls != Nil) {
                device = ((id (*)(id, SEL, mach_port_t))objc_msgSend)([cls alloc], @selector(initWithAcceleratorPort:), port);
            }
            shim_log("hakios-metal (%s): class=%s device=%s key=%s dir=%s cache=%s",
                     why, cls != Nil ? "found" : "MISSING",
                     device != nil ? "ok" : "nil", g_key, g_dir, g_cache_dir);
        } else {
            shim_log("hakios-metal bundle load failed: %s",
                     err ? [[err description] UTF8String] : "unknown");
        }
        if (device != nil) {
            return device;
        }
        why = "hakios-metal gave nil device";
    }

    void *h = dlopen(M2_REAL, RTLD_NOW);
    Class real_cls = h != NULL ? (Class)dlsym(h, "OBJC_CLASS_$_NativeAdrenoMetalDevice") : Nil;
    if (real_cls == Nil) {
        shim_log("NativeAdrenoMetal.real load failed from %s: %s", M2_REAL, dlerror() ?: "no class symbol");
        return nil;
    }
    device = ((id (*)(id, SEL, mach_port_t))objc_msgSend)([real_cls alloc], @selector(initWithAcceleratorPort:), port);
    shim_log("NativeAdrenoMetal.real (%s): device=%s%s", why, device != nil ? "ok" : "nil",
             device == nil ? " (expected when sheng-gpu-gl=1 installs NativeGL)" : "");
    return device;
}
@end
