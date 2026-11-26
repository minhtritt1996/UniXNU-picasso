// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// Ported from silenzio111/UniXNU-picasso 8d345d5 ("lock-screen 10 Hz root
// cause -- CA frame-rate arbitration"), where the same clamp lives in the
// native Metal plugin.  Included by the scoped UI injection library.
//
// CoreAnimation's frame-rate arbitration takes the home-screen clock icon's
// CADisplayLink request (min 10, max 120, preferred 10) as the target of the
// server display link, so every server-side animation and the compositor run
// at 10 Hz.  In every UI process, raise a preferred rate between 0 and 60 to
// 60 and a maximum below 60 to 60.  Other processes keep their own requests;
// a zero (unspecified) preference is left alone.
typedef struct {
    float minimum;
    float maximum;
    float preferred;
} PicassoFrameRateRange;

typedef void (*PicassoSetFrameRateRange)(id, SEL, PicassoFrameRateRange);
static PicassoSetFrameRateRange picasso_frame_rate_original;

static void picasso_frame_rate_note(const char *reason, PicassoFrameRateRange before, PicassoFrameRateRange after)
{
    static unsigned count;
    if (__atomic_fetch_add(&count, 1, __ATOMIC_RELAXED) >= 16) return;
    char line[192];
    int length = snprintf(line, sizeof(line),
                          "PICASSO_FRAME_RATE pid=%d reason=%s min=%.1f max=%.1f pref=%.1f->%.1f/%.1f\n",
                          getpid(), reason, (double)before.minimum, (double)before.maximum,
                          (double)before.preferred, (double)after.preferred, (double)after.maximum);
    int fd = open("/dev/console", O_WRONLY);
    if (fd >= 0) {
        if (length > 0 && (size_t)length < sizeof(line)) (void)write(fd, line, (size_t)length);
        close(fd);
    }
}

// UIKit's in-process animation link (scrolling, springs) asks for 20..30; like HakiOS
// (inject_sb.c, dl_max) drop its request so it runs at the panel's 120 Hz.
static char picasso_frame_rate_full;
typedef id (*PicassoDisplayLinkWith)(id, SEL, id, SEL);
static PicassoDisplayLinkWith picasso_frame_rate_link_original;
typedef void (*PicassoSetFps)(id, SEL, NSInteger);
static PicassoSetFps picasso_frame_rate_fps_original;

static id picasso_frame_rate_link(id cls, SEL selector, id target, SEL action)
{
    id link = picasso_frame_rate_link_original(cls, selector, target, action);
    if (link && target && !strcmp(object_getClassName(target), "UIViewInProcessAnimationManager"))
        objc_setAssociatedObject(link, &picasso_frame_rate_full, (id)kCFBooleanTrue, OBJC_ASSOCIATION_ASSIGN);
    return link;
}

static BOOL picasso_frame_rate_is_full(id link)
{
    return objc_getAssociatedObject(link, &picasso_frame_rate_full) != nil;
}

static void picasso_frame_rate_fps(id link, SEL selector, NSInteger fps)
{
    picasso_frame_rate_fps_original(link, selector, picasso_frame_rate_is_full(link) ? 0 : fps);
}

static void picasso_frame_rate_set(id link, SEL selector, PicassoFrameRateRange range)
{
    if (picasso_frame_rate_is_full(link)) {
        static const PicassoFrameRateRange panel = {0, 0, 0};
        picasso_frame_rate_note("full", range, panel);
        picasso_frame_rate_original(link, selector, panel);
        return;
    }
    PicassoFrameRateRange adjusted = range;
    if (adjusted.preferred > 0 && adjusted.preferred < 60) adjusted.preferred = 60;
    if (adjusted.maximum > 0 && adjusted.maximum < 60) adjusted.maximum = 60;
    if (adjusted.preferred != range.preferred || adjusted.maximum != range.maximum)
        picasso_frame_rate_note("raised", range, adjusted);
    picasso_frame_rate_original(link, selector, adjusted);
}

static void picasso_frame_rate_install(void)
{
    static const PicassoFrameRateRange none = {0, 0, 0};
    Class cls = objc_getClass("CADisplayLink");
    SEL selector = sel_registerName("setPreferredFrameRateRange:");
    Method method = cls ? class_getInstanceMethod(cls, selector) : NULL;
    BOOL valid = method && method_getNumberOfArguments(method) == 3;
    if (valid) {
        char *result = method_copyReturnType(method);
        char *argument = method_copyArgumentType(method, 2);
        valid = result && argument && !strcmp(result, "v") &&
                !strcmp(argument, "{CAFrameRateRange=fff}");
        free(result);
        free(argument);
    }
    if (!valid) {
        picasso_frame_rate_note("unavailable", none, none);
        return;
    }
    Method with = class_getClassMethod(cls, sel_registerName("displayLinkWithTarget:selector:"));
    Method fps = class_getInstanceMethod(cls, sel_registerName("setPreferredFramesPerSecond:"));
    if (!with || method_getNumberOfArguments(with) != 4 || !fps || method_getNumberOfArguments(fps) != 3) {
        picasso_frame_rate_note("unavailable", none, none);
        return;
    }
    picasso_frame_rate_original = (PicassoSetFrameRateRange)method_setImplementation(method, (IMP)picasso_frame_rate_set);
    picasso_frame_rate_link_original = (PicassoDisplayLinkWith)method_setImplementation(with, (IMP)picasso_frame_rate_link);
    picasso_frame_rate_fps_original = (PicassoSetFps)method_setImplementation(fps, (IMP)picasso_frame_rate_fps);
    picasso_frame_rate_note("installed", none, none);
}

__attribute__((constructor))
static void picasso_frame_rate_start(void)
{
    const char *program = getprogname();
    if (program && strcmp(program, "configd")) picasso_frame_rate_install();
}
