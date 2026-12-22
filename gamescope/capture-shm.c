/* Opt-in workaround for Sunshine's PipeWire memory-frame/DMABUF mismatch,
 * Gamescope PipeWire cursor overlay, and AMD iGPU NIS v1.0.3 spatial upscaling
 * (2K -> 4K when client resolution exceeds capture resolution).
 * Only enabled in the Sunshine process (or test harnesses).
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
#include "nis-upscale.h"

typedef void (*gl_tex_sub_image_2d_fn)(unsigned int target, int level, int xoffset, int yoffset,
                                       int width, int height, unsigned int format, unsigned int type,
                                       const void *pixels);
typedef void (*gl_shader_source_fn)(unsigned int shader, int count,
                                    const char *const *strings, const int *lengths);
typedef int (*cursor_overlay_fn)(int frame_w, int frame_h, const uint32_t *bg,
                                 int *out_x, int *out_y, int *out_w, int *out_h,
                                 uint32_t *patch, int max_dim);

static int enabled;
static int upscale_nis;
static float upscale_sharpness = 0.30f;

static _Atomic(__eglMustCastToProperFunctionPointerType (*)(const char *)) cached_real_egl_get;

static void *real_sym(void *handle, const char *name) {
    static void *(*real_symbol)(void *, const char *);
    if (!real_symbol) real_symbol = dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.2.5");
    return real_symbol(handle, name);
}

static __eglMustCastToProperFunctionPointerType call_real_egl_get(const char *name) {
    __eglMustCastToProperFunctionPointerType (*real_get)(const char *) =
        atomic_load_explicit(&cached_real_egl_get, memory_order_acquire);
    if (!real_get) {
        real_get = real_sym(RTLD_NEXT, "eglGetProcAddress");
        if (!real_get) {
            void *libegl = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_NOLOAD);
            if (!libegl) libegl = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_LOCAL);
            if (libegl) real_get = real_sym(libegl, "eglGetProcAddress");
        }
        if (real_get) atomic_store_explicit(&cached_real_egl_get, real_get, memory_order_release);
    }
    return real_get ? real_get(name) : NULL;
}

static float parse_sharpness_env(const char *val) {
    if (!val || !val[0]) return 0.30f;
    char buf[64];
    size_t i = 0;
    for (; val[i] && i + 1 < sizeof(buf); ++i) {
        buf[i] = (val[i] == ',') ? '.' : val[i];
    }
    buf[i] = '\0';
    char *end = NULL;
    float s = strtof(buf, &end);
    if (end == buf) return 0.30f;
    if (s > 1.0f && s <= 100.0f) s /= 100.0f;
    return nis_clampf(s, 0.0f, 1.0f);
}

__attribute__((constructor)) static void init(void) {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    const char *v = getenv("SUNSHINE_PIPEWIRE_FORCE_SHM");
    if (n < 0 || !v || strcmp(v, "1")) return;
    exe[n] = 0;
    const char *b = strrchr(exe, '/');
    const char *base = b ? b + 1 : exe;
    enabled = !strcmp(base, "sunshine") ||
              !strcmp(base, "vibeshine") ||
              !strcmp(base, "vibepollo") ||
              !strcmp(base, "input-route-check") ||
              !strcmp(base, "input-route-test") ||
              !strcmp(base, "nis-upscale-test");
    if (!enabled) return;

    fprintf(stderr, "[sunshine-shm] Explicit memory-frame conversion enabled\n");
    const char *up = getenv("SUNSHINE_UPSCALER");
    if (!up || !up[0] || !strcmp(up, "nis") || !strcmp(up, "1")) {
        upscale_nis = 1;
        upscale_sharpness = parse_sharpness_env(getenv("SUNSHINE_UPSCALER_SHARPNESS"));
    } else if (!strcmp(up, "off") || !strcmp(up, "0") || !strcmp(up, "none") || !strcmp(up, "bilinear")) {
        upscale_nis = 0;
    } else {
        upscale_nis = 1;
        upscale_sharpness = parse_sharpness_env(getenv("SUNSHINE_UPSCALER_SHARPNESS"));
    }
}

static EGLBoolean formats(EGLDisplay d, EGLint max, EGLint *out, EGLint *count) {
    (void)d; (void)max; (void)out;
    static int reported;
    if (!reported++) { fprintf(stderr, "[sunshine-shm] DMA-BUF format query intercepted; choosing RAM conversion\n"); }
    if (count) *count = 0;
    return EGL_TRUE;
}

static char *replace_all(char *s, const char *old_str, const char *new_str) {
    if (!s) return NULL;
    size_t a = strlen(old_str), b = strlen(new_str), count = 0;
    const char *p = s;
    while ((p = strstr(p, old_str)) != NULL) {
        count++;
        p += a;
    }
    if (count == 0) return s;
    size_t out_len = strlen(s) + 1 + count * b - count * a;
    char *out = malloc(out_len);
    if (!out) {
        free(s);
        return NULL;
    }
    char *dst = out;
    p = s;
    const char *hit;
    while ((hit = strstr(p, old_str)) != NULL) {
        size_t n = (size_t)(hit - p);
        memcpy(dst, p, n);
        dst += n;
        memcpy(dst, new_str, b);
        dst += b;
        p = hit + a;
    }
    strcpy(dst, p);
    free(s);
    return out;
}

static char *insert_before_first(char *s, const char *anchor, const char *prefix) {
    if (!s) return NULL;
    const char *hit = strstr(s, anchor);
    if (!hit) return s;
    size_t pre_len = strlen(prefix);
    size_t total = strlen(s) + pre_len + 1;
    char *out = malloc(total);
    if (!out) {
        free(s);
        return NULL;
    }
    size_t head = (size_t)(hit - s);
    memcpy(out, s, head);
    memcpy(out + head, prefix, pre_len);
    strcpy(out + head + pre_len, hit);
    free(s);
    return out;
}

static void shm_glShaderSource(unsigned int shader, int count,
                               const char *const *strings, const int *lengths) {
    static _Atomic(gl_shader_source_fn) cached_real_shader;
    static _Atomic int logged_y;
    static _Atomic int logged_scene;

    gl_shader_source_fn real_fn = atomic_load_explicit(&cached_real_shader, memory_order_acquire);
    if (!real_fn) {
        real_fn = (gl_shader_source_fn)call_real_egl_get("glShaderSource");
        if (!real_fn) real_fn = (gl_shader_source_fn)real_sym(RTLD_NEXT, "glShaderSource");
        if (real_fn) atomic_store_explicit(&cached_real_shader, real_fn, memory_order_release);
    }
    if (!real_fn) return;
    if (!enabled || !upscale_nis || count <= 0 || !strings) {
        real_fn(shader, count, strings, lengths);
        return;
    }

    size_t total = 0;
    for (int i = 0; i < count; ++i) {
        if (!strings[i]) continue;
        total += (lengths && lengths[i] >= 0) ? (size_t)lengths[i] : strlen(strings[i]);
    }
    char *src = malloc(total + 1);
    if (!src) {
        real_fn(shader, count, strings, lengths);
        return;
    }
    char *p = src;
    for (int i = 0; i < count; ++i) {
        if (!strings[i]) continue;
        size_t len = (lengths && lengths[i] >= 0) ? (size_t)lengths[i] : strlen(strings[i]);
        memcpy(p, strings[i], len);
        p += len;
    }
    *p = '\0';

    if (strstr(src, "#version 300 es") != NULL) {
        int is_convert_y = (strstr(src, "float y = dot(color_vec_y.xyz, rgb)") != NULL) &&
                           (strstr(src, "texture(image, tex).rgb") != NULL);
        int is_scene_frag = (strstr(src, "color = texture(image, tex);") != NULL) &&
                            (strstr(src, "color_vec_") == NULL);
        int is_other_sunshine = (strstr(src, "gl_VertexID >> 1") != NULL) ||
                                (strstr(src, "color_vec_u") != NULL) ||
                                (strstr(src, "color_vec_v") != NULL);

        if (is_convert_y || is_scene_frag) {
            char nis_glsl[32768];
            if (nis_format_glsl(upscale_sharpness, nis_glsl, sizeof(nis_glsl)) > 0) {
                src = replace_all(src, "precision lowp float;", "precision highp float;\nprecision highp int;");
                src = replace_all(src, "precision mediump float;", "precision highp float;\nprecision highp int;");
                src = replace_all(src, "uniform sampler2D image;", "uniform highp sampler2D image;");
                src = replace_all(src, "in vec2 tex;", "in highp vec2 tex;");
                src = insert_before_first(src, "void main", nis_glsl);
                if (is_convert_y) {
                    src = replace_all(src, "texture(image, tex).rgb", "sunshine_nis_sample(image, tex)");
                    if (src && !atomic_exchange(&logged_y, 1)) {
                        fprintf(stderr, "[sunshine-upscale] AMD GPU NIS v1.0.3 upscaler enabled on ConvertY.frag (sharpness=%.2f)\n",
                                (double)upscale_sharpness);
                    }
                } else {
                    src = replace_all(src, "color = texture(image, tex);", "color = sunshine_nis_sample_rgba(image, tex);");
                    if (src && !atomic_exchange(&logged_scene, 1)) {
                        fprintf(stderr, "[sunshine-upscale] AMD GPU NIS v1.0.3 upscaler enabled on Scene.frag (sharpness=%.2f)\n",
                                (double)upscale_sharpness);
                    }
                }
            }
        } else if (is_other_sunshine) {
            src = replace_all(src, "precision mediump float;", "precision highp float;");
            src = replace_all(src, "precision lowp float;", "precision highp float;");
        }
    }

    if (src) {
        const char *out_sources[1] = { src };
        real_fn(shader, 1, out_sources, NULL);
        free(src);
    } else {
        real_fn(shader, count, strings, lengths);
    }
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
    if (enabled && upscale_nis && name && !strcmp(name, "glShaderSource"))
        return (__eglMustCastToProperFunctionPointerType)shm_glShaderSource;
    return call_real_egl_get(name);
}

/* Sunshine's GL loader resolves EGL/GL functions through an explicit dlopen handle. */
void *dlsym(void *handle, const char *name) {
    if (enabled && !strcmp(name, "eglGetProcAddress")) {
        void *orig = real_sym(handle, name);
        if (orig) {
            atomic_store_explicit(
                &cached_real_egl_get,
                (__eglMustCastToProperFunctionPointerType (*)(const char *))orig,
                memory_order_release);
        }
        return (void *)eglGetProcAddress;
    }
    if (enabled && !strcmp(name, "eglQueryDmaBufFormatsEXT")) return (void *)formats;
    if (enabled && !strcmp(name, "glTexSubImage2D")) return (void *)shm_glTexSubImage2D;
    if (enabled && upscale_nis && !strcmp(name, "glShaderSource")) return (void *)shm_glShaderSource;
    return real_sym(handle, name);
}
