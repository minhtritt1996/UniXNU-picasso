#pragma once
#include <dispatch/dispatch.h>
#include <pthread.h>
#include <stddef.h>
#include <stdint.h>

/* Run Mesa AIR->NIR->ir3 shader compilation on a 4 MiB stack when called from a small (e.g. 512 KiB) CoreAnimation thread. */
struct picasso_prog_args {
    const void *vs_bc;
    size_t vs_sz;
    const hakios_metal_constant *vs_c;
    unsigned vs_n;
    const void *fs_bc;
    size_t fs_sz;
    const hakios_metal_constant *fs_c;
    unsigned fs_n;
    unsigned fmt;
    hakios_metal_program *ret;
};

static void *picasso_prog_trampoline(void *p) {
    struct picasso_prog_args *a = (struct picasso_prog_args *)p;
    a->ret = hakios_metal_program_new_bitcode_constants(
        a->vs_bc, a->vs_sz, a->vs_c, a->vs_n,
        a->fs_bc, a->fs_sz, a->fs_c, a->fs_n, a->fmt);
    return NULL;
}

static inline hakios_metal_program *picasso_program_new_bigstack(
    const void *vs_bc, size_t vs_sz, const hakios_metal_constant *vs_c, unsigned vs_n,
    const void *fs_bc, size_t fs_sz, const hakios_metal_constant *fs_c, unsigned fs_n,
    unsigned fmt) {
    if (pthread_get_stacksize_np(pthread_self()) >= (2u << 20)) {
        return hakios_metal_program_new_bitcode_constants(vs_bc, vs_sz, vs_c, vs_n, fs_bc, fs_sz, fs_c, fs_n, fmt);
    }
    struct picasso_prog_args args = {vs_bc, vs_sz, vs_c, vs_n, fs_bc, fs_sz, fs_c, fs_n, fmt, NULL};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 4u << 20);
    pthread_t th;
    if (pthread_create(&th, &attr, picasso_prog_trampoline, &args) == 0) {
        pthread_join(th, NULL);
        pthread_attr_destroy(&attr);
        return args.ret;
    }
    pthread_attr_destroy(&attr);
    return hakios_metal_program_new_bitcode_constants(vs_bc, vs_sz, vs_c, vs_n, fs_bc, fs_sz, fs_c, fs_n, fmt);
}

struct picasso_kern_args {
    const void *bc;
    size_t sz;
    const hakios_metal_constant *c;
    unsigned n;
    hakios_metal_kernel *ret;
};

static void *picasso_kern_trampoline(void *p) {
    struct picasso_kern_args *a = (struct picasso_kern_args *)p;
    a->ret = hakios_metal_kernel_compile_bitcode_constants(a->bc, a->sz, a->c, a->n);
    return NULL;
}

static inline hakios_metal_kernel *picasso_kernel_compile_bigstack(
    const void *bc, size_t sz, const hakios_metal_constant *c, unsigned n) {
    if (pthread_get_stacksize_np(pthread_self()) >= (2u << 20)) {
        return hakios_metal_kernel_compile_bitcode_constants(bc, sz, c, n);
    }
    struct picasso_kern_args args = {bc, sz, c, n, NULL};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 4u << 20);
    pthread_t th;
    if (pthread_create(&th, &attr, picasso_kern_trampoline, &args) == 0) {
        pthread_join(th, NULL);
        pthread_attr_destroy(&attr);
        return args.ret;
    }
    pthread_attr_destroy(&attr);
    return hakios_metal_kernel_compile_bitcode_constants(bc, sz, c, n);
}

/*
 * Avoid std::terminate (EDEADLK) when -[HakiosMetalCommandQueue dealloc] runs on
 * CommandQueue::waiter() itself (via hm_completed releasing the last CommandBuffer).
 */
static inline void picasso_queue_free_async(hakios_metal_queue *q) {
    if (q == NULL) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        hakios_metal_queue_free(q);
    });
}

#define hakios_metal_program_new_bitcode_constants picasso_program_new_bigstack
#define hakios_metal_kernel_compile_bitcode_constants picasso_kernel_compile_bigstack
#define hakios_metal_queue_free picasso_queue_free_async
