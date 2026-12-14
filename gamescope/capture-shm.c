/* Opt-in workaround for Sunshine's PipeWire memory-frame/DMABUF mismatch and
 * Gamescope PipeWire cursor overlay. Only enabled in the Sunshine process (or
 * test harnesses). Forces format discovery to select RAM upload and composites
 * the active XFixes cursor over uploaded Gamescope frames when active.
 */
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <dlfcn.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>

typedef void (*gl_tex_sub_image_2d_fn)(unsigned int target, int level, int xoffset, int yoffset,
                                       int width, int height, unsigned int format, unsigned int type,
                                       const void *pixels);
typedef int (*cursor_overlay_fn)(int frame_w, int frame_h, const uint32_t *bg,
                                 int *out_x, int *out_y, int *out_w, int *out_h,
                                 uint32_t *patch, int max_dim);

static int enabled;

static void *real_sym(void *handle, const char *name) {
    static void *(*real_symbol)(void *, const char *);
    if (!real_symbol) real_symbol = dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.2.5");
    return real_symbol(handle, name);
}

static __eglMustCastToProperFunctionPointerType call_real_egl_get(const char *name) {
    static __eglMustCastToProperFunctionPointerType (*real_get)(const char *);
    if (!real_get) real_get = real_sym(RTLD_NEXT, "eglGetProcAddress");
    return real_get ? real_get(name) : NULL;
}

__attribute__((constructor)) static void init(void) {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    const char *v = getenv("SUNSHINE_PIPEWIRE_FORCE_SHM");
    if (n < 0 || !v || strcmp(v, "1")) return;
    exe[n] = 0;
    const char *b = strrchr(exe, '/');
    const char *base = b ? b + 1 : exe;
    enabled = !strcmp(base, "sunshine") || !strcmp(base, "input-route-check") || !strcmp(base, "input-route-test");
    if (enabled) fprintf(stderr, "[sunshine-shm] Explicit memory-frame conversion enabled\n");
}

static EGLBoolean formats(EGLDisplay d, EGLint max, EGLint *out, EGLint *count) {
    (void)d; (void)max; (void)out;
    static int reported;
    if (!reported++) { fprintf(stderr, "[sunshine-shm] DMA-BUF format query intercepted; choosing RAM conversion\n"); }
    if (count) *count = 0;
    return EGL_TRUE;
}

static void shm_glTexSubImage2D(unsigned int target, int level, int xoffset, int yoffset,
                                int width, int height, unsigned int format, unsigned int type,
                                const void *pixels) {
    static _Atomic(gl_tex_sub_image_2d_fn) cached_real_tex;
    static _Atomic(cursor_overlay_fn) cached_overlay;
    static _Atomic int overlay_looked_up;

    gl_tex_sub_image_2d_fn real_fn = atomic_load_explicit(&cached_real_tex, memory_order_acquire);
    if (!real_fn) {
        real_fn = (gl_tex_sub_image_2d_fn)call_real_egl_get("glTexSubImage2D");
        if (!real_fn) real_fn = (gl_tex_sub_image_2d_fn)real_sym(RTLD_NEXT, "glTexSubImage2D");
        if (real_fn) atomic_store_explicit(&cached_real_tex, real_fn, memory_order_release);
    }
    if (!real_fn) return;

    real_fn(target, level, xoffset, yoffset, width, height, format, type, pixels);

    if (enabled && target == 0x0DE1 && level == 0 && xoffset == 0 && yoffset == 0 &&
        width >= 64 && height >= 64 && format == 0x80E1 && type == 0x1401 && pixels != NULL) {
        if (!atomic_load_explicit(&overlay_looked_up, memory_order_acquire)) {
            cursor_overlay_fn fn = (cursor_overlay_fn)real_sym(RTLD_DEFAULT, "gamescope_cursor_overlay");
            atomic_store_explicit(&cached_overlay, fn, memory_order_release);
            atomic_store_explicit(&overlay_looked_up, 1, memory_order_release);
        }
        cursor_overlay_fn overlay_fn = atomic_load_explicit(&cached_overlay, memory_order_acquire);
        if (overlay_fn) {
            uint32_t patch[128 * 128];
            int cx = 0, cy = 0, cw = 0, ch = 0;
            if (overlay_fn(width, height, (const uint32_t *)pixels, &cx, &cy, &cw, &ch, patch, 128)) {
                real_fn(target, level, cx, cy, cw, ch, format, type, patch);
            }
        }
    }
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *name) {
    if (enabled && name && !strcmp(name, "eglQueryDmaBufFormatsEXT"))
        return (__eglMustCastToProperFunctionPointerType)formats;
    if (enabled && name && !strcmp(name, "glTexSubImage2D"))
        return (__eglMustCastToProperFunctionPointerType)shm_glTexSubImage2D;
    return call_real_egl_get(name);
}

/* Sunshine's GL loader resolves EGL/GL functions through an explicit dlopen handle. */
void *dlsym(void *handle, const char *name) {
    if (enabled && !strcmp(name, "eglGetProcAddress")) return (void *)eglGetProcAddress;
    if (enabled && !strcmp(name, "eglQueryDmaBufFormatsEXT")) return (void *)formats;
    if (enabled && !strcmp(name, "glTexSubImage2D")) return (void *)shm_glTexSubImage2D;
    return real_sym(handle, name);
}
