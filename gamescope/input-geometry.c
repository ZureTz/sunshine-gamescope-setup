/* Preserve the real KDE Wayland connection (including EGL/dmabuf protocols),
 * but present one Gamescope-sized output to Sunshine's own geometry listeners.
 * Mesa/EGL listeners and desktop capture keep the original monitor metadata.
 */
#define _GNU_SOURCE
#include <wayland-client.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "input-geometry.h"
#include "input-geometry-build/xdg-output-client.h"

extern int input_geometry_active(void);
static int pixel_width, pixel_height;
struct listener {
    struct wl_proxy *proxy;
    struct wl_display *display;
    const void *original;
    void *data;
    uint32_t first_output;
    struct listener *next;
};
static struct listener *listeners;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static struct listener *find_listener(struct wl_proxy *proxy) {
    pthread_mutex_lock(&lock);
    struct listener *found = listeners;
    while (found && found->proxy != proxy) found = found->next;
    pthread_mutex_unlock(&lock);
    return found;
}

static void global(void *data, struct wl_registry *registry, uint32_t id, const char *interface, uint32_t version) {
    struct listener *l = find_listener((struct wl_proxy *)registry);
    if (!strcmp(interface, "wl_output")) {
        if (l->first_output) return;
        l->first_output = id;
    }
    const struct wl_registry_listener *original = l->original;
    if (original->global) original->global(data, registry, id, interface, version);
}
static void removed(void *data, struct wl_registry *registry, uint32_t id) {
    struct listener *l = find_listener((struct wl_proxy *)registry);
    const struct wl_registry_listener *original = l->original;
    if (original->global_remove) original->global_remove(data, registry, id);
}
static const struct wl_registry_listener registry_listener = { global, removed };

static void geometry(void *data, struct wl_output *output, int32_t x, int32_t y,
                     int32_t mm_width, int32_t mm_height, int32_t subpixel,
                     const char *make, const char *model, int32_t transform) {
    (void)x; (void)y; (void)transform;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct wl_output_listener *original = l->original;
    if (original->geometry) original->geometry(data, output, 0, 0, mm_width, mm_height,
                                               subpixel, make, model, WL_OUTPUT_TRANSFORM_NORMAL);
}
static void mode(void *data, struct wl_output *output, uint32_t flags, int32_t width, int32_t height, int32_t refresh) {
    (void)width; (void)height;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct wl_output_listener *original = l->original;
    if (original->mode) original->mode(data, output, flags, pixel_width, pixel_height, refresh);
}
static void done(void *data, struct wl_output *output) {
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct wl_output_listener *original = l->original;
    if (original->done) original->done(data, output);
}
static void scale(void *data, struct wl_output *output, int32_t value) {
    (void)value;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct wl_output_listener *original = l->original;
    if (original->scale) original->scale(data, output, 1);
}
static void output_name(void *data, struct wl_output *output, const char *name) {
    (void)name;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct wl_output_listener *original = l->original;
    if (original->name) original->name(data, output, "Gamescope-Input");
}
static void output_description(void *data, struct wl_output *output, const char *description) {
    (void)description;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct wl_output_listener *original = l->original;
    if (original->description) original->description(data, output, "Gamescope capture coordinate space");
}
static const struct wl_output_listener output_listener = {
    geometry, mode, done, scale, output_name, output_description
};

static void position(void *data, struct zxdg_output_v1 *output, int32_t x, int32_t y) {
    (void)x; (void)y;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct zxdg_output_v1_listener *original = l->original;
    if (original->logical_position) original->logical_position(data, output, 0, 0);
}
static void size(void *data, struct zxdg_output_v1 *output, int32_t width, int32_t height) {
    (void)width; (void)height;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct zxdg_output_v1_listener *original = l->original;
    if (original->logical_size) original->logical_size(data, output, pixel_width, pixel_height);
}
static void xdg_done(void *data, struct zxdg_output_v1 *output) {
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct zxdg_output_v1_listener *original = l->original;
    if (original->done) original->done(data, output);
}
static void xdg_name(void *data, struct zxdg_output_v1 *output, const char *name) {
    (void)name;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct zxdg_output_v1_listener *original = l->original;
    if (original->name) original->name(data, output, "Gamescope-Input");
}
static void xdg_description(void *data, struct zxdg_output_v1 *output, const char *description) {
    (void)description;
    struct listener *l = find_listener((struct wl_proxy *)output);
    const struct zxdg_output_v1_listener *original = l->original;
    if (original->description) original->description(data, output, "Gamescope capture coordinate space");
}
static const struct zxdg_output_v1_listener xdg_listener = { position, size, xdg_done, xdg_name, xdg_description };

static int host_listener(void (*callback)(void)) {
    Dl_info info;
    if (!dladdr((const void *)callback, &info) || !info.dli_fname) return 0;
    const char *name = strrchr(info.dli_fname, '/');
    name = name ? name + 1 : info.dli_fname;
    return !strcmp(name, "sunshine") || !strcmp(name, "vibeshine") || !strcmp(name, "vibepollo") ||
           !strcmp(name, "input-route-check") || !strcmp(name, "input-route-test");
}

int wl_proxy_add_listener(struct wl_proxy *proxy, void (**implementation)(void), void *data) {
    static int (*real_add)(struct wl_proxy *, void (**)(void), void *);
    if (!real_add) real_add = dlsym(RTLD_NEXT, "wl_proxy_add_listener");
    const void *replacement = NULL;
    if (pixel_width > 0 && input_geometry_active() && implementation && host_listener(implementation[0])) {
        const char *type = wl_proxy_get_class(proxy);
        if (!strcmp(type, "wl_registry")) replacement = &registry_listener;
        else if (!strcmp(type, "wl_output")) replacement = &output_listener;
        else if (!strcmp(type, "zxdg_output_v1")) replacement = &xdg_listener;
    }
    if (!replacement) return real_add(proxy, implementation, data);
    struct listener *l = calloc(1, sizeof *l);
    if (!l) return -1;
    *l = (struct listener){ .proxy = proxy, .display = wl_proxy_get_display(proxy), .original = implementation, .data = data };
    /* Keep Wayland's user data unchanged. Callbacks find their adapter by
     * proxy, so application get/set_user_data calls retain normal semantics. */
    pthread_mutex_lock(&lock);
    l->next = listeners; listeners = l;
    int result = real_add(proxy, (void (**)(void))replacement, data);
    if (result) { listeners = l->next; free(l); }
    pthread_mutex_unlock(&lock);
    return result;
}

void wl_display_disconnect(struct wl_display *display) {
    static void (*real_disconnect)(struct wl_display *);
    if (!real_disconnect) real_disconnect = dlsym(RTLD_NEXT, "wl_display_disconnect");
    real_disconnect(display);
    pthread_mutex_lock(&lock);
    for (struct listener **p = &listeners; *p;) {
        struct listener *l = *p;
        if (l->display == display) { *p = l->next; free(l); }
        else p = &l->next;
    }
    pthread_mutex_unlock(&lock);
}
int input_geometry_start(int width, int height) {
    pixel_width = width; pixel_height = height;
    return width > 0 && height > 0 && getenv("GAMESCOPE_DESKTOP_WAYLAND") ? 0 : -1;
}
const char *input_geometry_name(void) { return pixel_width > 0 ? getenv("GAMESCOPE_DESKTOP_WAYLAND") : NULL; }
void input_geometry_stop(void) {}
