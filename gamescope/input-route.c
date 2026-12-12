/* Route ONLY Sunshine's virtual keyboard/mice to its Gamescope Xwayland.
 * No physical input is opened or grabbed. Gamepad writes remain unchanged.
 * Build: sh build-input-route.sh
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>
#include <libevdev/libevdev.h>
#include <libevdev/libevdev-uinput.h>
#include <linux/input.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <stdatomic.h>
#include <pthread.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/mman.h>
#include "input-geometry.h"

#define MAXFD 65536
static _Atomic unsigned char routes[MAXFD];
static int enabled;
static Display *display;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
struct absolute_state { int x, y, min_x, max_x, min_y, max_y, dirty; };
static struct absolute_state absolute[MAXFD];
/* Shared byte updated only when an application selects a capture source.
 * No file reads, polling or configuration writes in the input hot path.
 * 0 = private Gamescope; 1 = the user's KDE desktop.
 */
static const volatile unsigned char *capture_mode;
static int desktop_mode(void) { return enabled && capture_mode && *capture_mode == 1; }
int input_geometry_active(void) { return enabled && !desktop_mode(); }

__attribute__((constructor)) static void init_route(void) {
    const char *value = getenv("GAMESCOPE_INPUT_REDIRECT");
    enabled = value && !strcmp(value, "1");
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe)-1);
    if (n < 0) enabled = 0;
    else {
        exe[n] = 0;
        const char *base = strrchr(exe, '/');
        base = base ? base+1 : exe;
        if (strcmp(base, "sunshine") && strcmp(base, "input-route-check")) enabled = 0;
    }
    if (enabled) {
        XInitThreads();
        if (getenv("GAMESCOPE_INPUT_GEOMETRY")) {
            Display *geometry = XOpenDisplay(NULL);
            if (geometry) {
                int width = DisplayWidth(geometry, 0), height = DisplayHeight(geometry, 0);
                if (!input_geometry_start(width, height))
                    fprintf(stderr, "[sunshine-input] Virtual input geometry: %dx%d at 0,0\n", width, height);
                else fprintf(stderr, "[sunshine-input] Could not start virtual input geometry\n");
                XCloseDisplay(geometry);
            }
        }
        const char *path = getenv("GAMESCOPE_CAPTURE_MODE");
        if (path) {
            int fd = open(path, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                void *p = mmap(NULL, 1, PROT_READ, MAP_SHARED, fd, 0);
                if (p != MAP_FAILED) capture_mode = p;
                syscall(SYS_close, fd);
            }
        }
        fprintf(stderr, "[sunshine-input] Capture source routing ready: %s\n",
                desktop_mode() ? "KDE desktop" : "Gamescope");
        /* Never preload this helper into applications launched by Sunshine. */
        unsetenv("LD_PRELOAD");
    }
}

__attribute__((destructor)) static void stop_route(void) { input_geometry_stop(); }

/* Sunshine queries Wayland output geometry when a capture starts. Follow
 * the selected source so desktop absolute/touch input uses KDE's geometry.
 * Other processes never load this library, including the KDE helper.
 */
struct wl_display;
struct wl_display *wl_display_connect(const char *name) {
    static struct wl_display *(*real_connect)(const char *);
    if (!real_connect) real_connect = dlsym(RTLD_NEXT, "wl_display_connect");
    if (!real_connect) { errno = ENOSYS; return NULL; }
    const char *desktop = getenv("GAMESCOPE_DESKTOP_WAYLAND");
    const char *geometry = enabled ? input_geometry_name() : NULL;
    return real_connect(desktop_mode() && desktop ? desktop : geometry ? geometry : name);
}

int libevdev_uinput_create_from_device(const struct libevdev *dev, int fd,
                                      struct libevdev_uinput **out) {
    static int (*real_create)(const struct libevdev *, int, struct libevdev_uinput **);
    if (!real_create) real_create = dlsym(RTLD_NEXT, "libevdev_uinput_create_from_device");
    if (!real_create) return -ENOSYS;
    int result = real_create(dev, fd, out);
    if (!result && enabled && fd >= 0 && fd < MAXFD) {
        const char *name = libevdev_get_name(dev);
        if (!name) return result;
        int kind = !strcmp(name, "libvirtualhid Keyboard") ? 1 :
                   !strcmp(name, "libvirtualhid Mouse") ? 2 :
                   !strcmp(name, "libvirtualhid Mouse (Absolute)") ? 3 : 0;
        if (kind == 3) {
            const struct input_absinfo *x = libevdev_get_abs_info(dev, ABS_X);
            const struct input_absinfo *y = libevdev_get_abs_info(dev, ABS_Y);
            absolute[fd] = (struct absolute_state){
                .min_x = x ? x->minimum : 0, .max_x = x ? x->maximum : 65535,
                .min_y = y ? y->minimum : 0, .max_y = y ? y->maximum : 65535,
                .x = x ? x->value : 0, .y = y ? y->value : 0
            };
        }
        atomic_store(&routes[fd], kind);
        if (kind) fprintf(stderr, "[gamescope-input] Routing %s to %s\n", name, getenv("DISPLAY"));
    }
    return result;
}

static int open_display(void) {
    if (display) return 1;
    display = XOpenDisplay(NULL);
    if (!display) return 0;
    int a, b, c, d;
    if (!XTestQueryExtension(display, &a, &b, &c, &d)) {
        XCloseDisplay(display); display = NULL; return 0;
    }
    XTestGrabControl(display, True);
    return 1;
}

static void button(unsigned int n, int down) {
    XTestFakeButtonEvent(display, n, down, CurrentTime);
}

static int screen_axis(int value, int minimum, int maximum, int pixels) {
    if (maximum <= minimum || pixels <= 1) return 0;
    if (value < minimum) value = minimum;
    if (value > maximum) value = maximum;
    return (int)(((long long)value - minimum) * (pixels - 1) / ((long long)maximum - minimum));
}

static void event(unsigned char kind, int fd, const struct input_event *e) {
    struct absolute_state *axis = &absolute[fd];
    if (e->type == EV_KEY) {
        if (kind == 1) {
            if (e->code <= 247 && e->value != 2)
                XTestFakeKeyEvent(display, e->code + 8, e->value != 0, CurrentTime);
        } else {
            unsigned int n = e->code == BTN_LEFT ? 1 : e->code == BTN_MIDDLE ? 2 :
                             e->code == BTN_RIGHT ? 3 : e->code == BTN_SIDE ? 8 :
                             e->code == BTN_EXTRA ? 9 : 0;
            if (n) button(n, e->value != 0);
        }
    } else if (e->type == EV_REL) {
        if (e->code == REL_X || e->code == REL_Y)
            XTestFakeRelativeMotionEvent(display, e->code == REL_X ? e->value : 0,
                                        e->code == REL_Y ? e->value : 0, CurrentTime);
        else if (e->code == REL_WHEEL || e->code == REL_HWHEEL) {
            unsigned int n = e->code == REL_WHEEL ? (e->value > 0 ? 4 : 5) : (e->value > 0 ? 7 : 6);
            for (int i = 0; i < abs(e->value) && i < 32; ++i) { button(n, 1); button(n, 0); }
        }
        /* High-resolution wheel events accompany legacy events; avoid doubling. */
    } else if (e->type == EV_ABS && kind == 3) {
        if (e->code == ABS_X) { axis->x = e->value; axis->dirty = 1; }
        if (e->code == ABS_Y) { axis->y = e->value; axis->dirty = 1; }
    } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
        if (kind == 3 && axis->dirty) {
            int x = screen_axis(axis->x, axis->min_x, axis->max_x, DisplayWidth(display, 0));
            int y = screen_axis(axis->y, axis->min_y, axis->max_y, DisplayHeight(display, 0));
            XTestFakeMotionEvent(display, -1, x, y, CurrentTime);
            axis->dirty = 0;
        }
        XFlush(display);
    }
}

ssize_t write(int fd, const void *buf, size_t count) {
    unsigned char kind = fd >= 0 && fd < MAXFD ? atomic_load(&routes[fd]) : 0;
    if (!kind || desktop_mode()) return syscall(SYS_write, fd, buf, count);
    if (count % sizeof(struct input_event)) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&mutex);
    if (!open_display()) {
        pthread_mutex_unlock(&mutex); errno = ENOTCONN; return -1;
    }
    const struct input_event *events = buf;
    for (size_t i = 0; i < count / sizeof(*events); ++i) event(kind, fd, &events[i]);
    pthread_mutex_unlock(&mutex);
    return count;
}

int close(int fd) {
    if (fd >= 0 && fd < MAXFD) atomic_store(&routes[fd], 0);
    return syscall(SYS_close, fd);
}
