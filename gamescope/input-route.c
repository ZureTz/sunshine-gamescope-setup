/* Route ONLY Sunshine's virtual keyboard/mice/touch devices to its Gamescope Xwayland.
 * No physical input is opened or grabbed. Gamepad writes remain unchanged.
 * Build: sh build-input-route.sh
 */
#define _GNU_SOURCE
#include <xcb/xcb.h>
#include <xcb/xtest.h>
#include <xcb/xfixes.h>
#include <libevdev/libevdev.h>
#include <libevdev/libevdev-uinput.h>
#include <linux/input.h>
#include <linux/uhid.h>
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
#include <signal.h>
#include <stdint.h>
#include <time.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "input-geometry.h"

#define MAXFD 65536
#define CUR_MAX_DIM 128

enum route_kind {
    ROUTE_NONE = 0,
    ROUTE_KBD = 1,
    ROUTE_REL_MOUSE = 2,
    ROUTE_ABS_MOUSE = 3,
    ROUTE_TOUCHSCREEN = 4,
    ROUTE_PEN_TABLET = 5,
    ROUTE_UHID_XBOX = 6,
    ROUTE_EVDEV_XBOX = 7,
};

#define MAX_XBOX_SLOTS 4
#define XBOX_REP_ID 0x01u
#define XBOX_B14_FACE_MASK 0x1bu
#define XBOX_B14_LB 0x40u
#define XBOX_B14_RB 0x80u
#define XBOX_B15_VIEW 0x04u
#define XBOX_B15_MENU 0x08u
#define XBOX_B15_GUIDE 0x10u
#define XBOX_B15_THUMB_MASK 0x60u

#define VIEW_HOLD_FLUSH_NS 300000000ULL
#define VIEW_TAP_HOLD_NS 45000000ULL
#define RB_EARLY_SLOP_NS 180000000ULL
#define SYNTH_GUIDE_MIN_VIEW_NS 400000000ULL
#define SYNTH_GUIDE_WINDOW_NS 150000000ULL
#define SYNTH_GUIDE_HOLD_NS 100000000ULL
#define GUIDE_STICK_DEADZONE 4096

static _Atomic unsigned char routes[MAXFD];
static int enabled;
static int screenshot_chord_enabled = 1;
static xcb_connection_t *conn;
static xcb_window_t root_win;
static int root_w;
static int root_h;
static uint32_t display_generation;
static char active_display_name[64];
static uint8_t xfixes_first_event;

static xcb_atom_t atom_gs_focused;
static xcb_atom_t atom_net_active;
static xcb_atom_t atom_steam_overlay;
static xcb_atom_t atom_cursor_visible;

static xcb_window_t focused_win;
static int win_x;
static int win_y;
static int win_w;
static int win_h;
static int focus_dirty;
static uint64_t last_focus_check_ns;

static int cursor_surf_x;
static int cursor_surf_y;
static int cursor_pos_valid;
static uint64_t last_ptr_sync_ns;
static _Atomic uint64_t last_mouse_ns;

static uint32_t cur_pixels[CUR_MAX_DIM * CUR_MAX_DIM];
static int cur_w;
static int cur_h;
static int cur_xhot;
static int cur_yhot;
static int cur_has_alpha;
static int cursor_dirty;

static size_t capture_mode_size;
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t applist_sync_mutex = PTHREAD_MUTEX_INITIALIZER;
static char supervisor_sock_path[256];
static uint64_t last_applist_sync_ns;
#define APPLIST_SYNC_MIN_INTERVAL_NS 1000000000ULL

static pthread_mutex_t proc_race_mutex = PTHREAD_MUTEX_INITIALIZER;
#define PROC_OWNER_SLOTS 4
#define PROC_OWNER_HOLD_NS 60000000000ULL
struct proc_teardown_owner {
    pid_t pid;
    pthread_t thread;
    uint64_t until_ns;
};
static struct proc_teardown_owner proc_owners[PROC_OWNER_SLOTS];
static pthread_t chord_thread;
static pthread_cond_t chord_cond;
static int chord_thread_started;
static int chord_cond_init;
static int chord_stop;

struct xbox_chord_state {
    int fd;
    int active;
    int is_evdev;
    int phys_view;
    int phys_rb;
    int phys_guide;
    int out_view;
    int out_rb;
    int out_guide;
    uint16_t raw_other_mask;
    int raw_abs[6];
    int view_pending;
    int chord_active;
    int suppress_view;
    int suppress_rb;
    int suppress_guide;
    int f12_down;
    uint64_t rb_down_ns;
    uint64_t view_down_ns;
    uint64_t last_long_view_up_ns;
    uint64_t view_flush_due_ns;
    uint64_t tap_rel_due_ns;
    uint64_t synth_guide_due_ns;
    int has_last_ev;
    struct uhid_event last_ev;
};
static struct xbox_chord_state xbox_slots[MAX_XBOX_SLOTS] = {
    {.fd = -1}, {.fd = -1}, {.fd = -1}, {.fd = -1},
};

struct absolute_state {
    int x, y, min_x, max_x, min_y, max_y;
    int dirty, slot, primary_slot, touch_down, pending_down, pending_up;
};
static struct absolute_state absolute[MAXFD];

/* Shared mmap updated when capture source or Gamescope generation changes.
 * Byte 0: 0 = private Gamescope; 1 = the user's KDE desktop.
 * Bytes 4..7: uint32 generation; Bytes 8..63: active Gamescope DISPLAY name.
 */
static const volatile unsigned char *capture_mode;
static int desktop_mode(void) { return enabled && capture_mode && *capture_mode == 1; }
int input_geometry_active(void) { return enabled && !desktop_mode(); }

static uint64_t monotonic_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int round_int(double v) {
    return (int)(v >= 0.0 ? v + 0.5 : v - 0.5);
}

static void record_mouse_activity(uint64_t now_ns) {
    if (!now_ns) now_ns = monotonic_ns();
    atomic_store_explicit(&last_mouse_ns, now_ns, memory_order_relaxed);
}

__attribute__((constructor)) static void init_route(void) {
    const char *value = getenv("GAMESCOPE_INPUT_REDIRECT");
    enabled = value && !strcmp(value, "1");
    const char *chord_env = getenv("SUNSHINE_SCREENSHOT_CHORD");
    screenshot_chord_enabled = !(chord_env && (!strcmp(chord_env, "0") ||
                                               !strcmp(chord_env, "off") ||
                                               !strcmp(chord_env, "false") ||
                                               !strcmp(chord_env, "none")));
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n < 0) enabled = 0;
    else {
        exe[n] = 0;
        const char *base = strrchr(exe, '/');
        base = base ? base + 1 : exe;
        if (strcmp(base, "sunshine") && strcmp(base, "vibeshine") && strcmp(base, "vibepollo") &&
            strcmp(base, "input-route-check") && strcmp(base, "input-route-test"))
            enabled = 0;
    }
    if (enabled) {
        if (getenv("GAMESCOPE_INPUT_GEOMETRY")) {
            int ok = 0;
            xcb_connection_t *geom = xcb_connect(NULL, NULL);
            if (geom && !xcb_connection_has_error(geom)) {
                const xcb_setup_t *setup = xcb_get_setup(geom);
                xcb_screen_iterator_t it = xcb_setup_roots_iterator(setup);
                if (it.rem > 0 && it.data) {
                    int width = it.data->width_in_pixels;
                    int height = it.data->height_in_pixels;
                    if (!input_geometry_start(width, height)) {
                        fprintf(stderr, "[sunshine-input] Virtual input geometry: %dx%d at 0,0\n", width, height);
                        ok = 1;
                    }
                }
            }
            if (geom) xcb_disconnect(geom);
            if (!ok) fprintf(stderr, "[sunshine-input] Could not start virtual input geometry\n");
        }
        const char *path = getenv("GAMESCOPE_CAPTURE_MODE");
        if (path) {
            int fd = open(path, O_RDONLY | O_CLOEXEC);
            if (fd >= 0) {
                struct stat st;
                size_t map_len = (fstat(fd, &st) == 0 && st.st_size >= 64) ? 64 : 1;
                void *p = mmap(NULL, map_len, PROT_READ, MAP_SHARED, fd, 0);
                if (p != MAP_FAILED) {
                    capture_mode = p;
                    capture_mode_size = map_len;
                }
                syscall(SYS_close, fd);
            }
        }
        const char *sup = getenv("SUNSHINE_SUPERVISOR_SOCK");
        if (sup && sup[0] && strlen(sup) < sizeof(supervisor_sock_path)) {
            snprintf(supervisor_sock_path, sizeof(supervisor_sock_path), "%s", sup);
        }
        fprintf(stderr, "[sunshine-input] Capture source routing ready: %s\n",
                desktop_mode() ? "KDE desktop" : "Gamescope");
        /* Never preload this helper into applications launched by Sunshine. */
        unsetenv("LD_PRELOAD");
        unsetenv("SUNSHINE_SUPERVISOR_SOCK");
    }
}

__attribute__((destructor)) static void stop_route(void) {
    pthread_t th = 0;
    int join = 0;
    pthread_mutex_lock(&mutex);
    chord_stop = 1;
    if (chord_cond_init) pthread_cond_broadcast(&chord_cond);
    if (chord_thread_started) {
        th = chord_thread;
        chord_thread_started = 0;
        join = 1;
    }
    pthread_mutex_unlock(&mutex);
    if (join) pthread_join(th, NULL);
    input_geometry_stop();
}

static void sync_games_before_applist(void) {
    if (!enabled || !supervisor_sock_path[0]) return;
    int saved_errno = errno;
    pthread_mutex_lock(&applist_sync_mutex);
    uint64_t now_ns = monotonic_ns();
    if (last_applist_sync_ns && now_ns - last_applist_sync_ns < APPLIST_SYNC_MIN_INTERVAL_NS) {
        pthread_mutex_unlock(&applist_sync_mutex);
        errno = saved_errno;
        return;
    }
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0) {
        struct timeval snd_tv = {.tv_sec = 2, .tv_usec = 0};
        struct timeval rcv_tv = {.tv_sec = 5, .tv_usec = 0};
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));
        struct sockaddr_un addr;
        memset(&addr, 0, sizeof(addr));
        addr.sun_family = AF_UNIX;
        size_t slen = strlen(supervisor_sock_path);
        if (slen < sizeof(addr.sun_path)) {
            memcpy(addr.sun_path, supervisor_sock_path, slen + 1);
            if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
                static const char req[] = "{\"command\":\"sync-games\"}\n";
                ssize_t sent = send(fd, req, sizeof(req) - 1, MSG_NOSIGNAL);
                if (sent == (ssize_t)(sizeof(req) - 1)) {
                    char resp[256];
                    ssize_t got = recv(fd, resp, sizeof(resp) - 1, 0);
                    (void)got;
                }
                last_applist_sync_ns = monotonic_ns();
            }
        }
        syscall(SYS_close, fd);
    }
    pthread_mutex_unlock(&applist_sync_mutex);
    errno = saved_errno;
}

void gamescope_sync_games_before_applist(void) {
    sync_games_before_applist();
}

/* Sunshine checks std::filesystem::last_write_time(apps.json, ec) on every
 * Moonlight /applist request before reloading apps.json. Trigger an on-demand
 * Steam library sync right before stat'ing apps.json so newly installed or
 * uninstalled games appear immediately without background polling.
 */
int64_t _ZNSt10filesystem15last_write_timeERKNS_7__cxx114pathERSt10error_code(
    const void *path, void *ec) {
    static int64_t (*real_lwt)(const void *, void *);
    if (!real_lwt) {
        real_lwt = dlsym(RTLD_NEXT, "_ZNSt10filesystem15last_write_timeERKNS_7__cxx114pathERSt10error_code");
    }
    sync_games_before_applist();
    if (!real_lwt) return 0;
    return real_lwt(path, ec);
}

/* Guard Sunshine's proc_t::running() vs proc_t::terminate() data race.
 * Sunshine calls proc_t::running() from /serverinfo and controlBroadcastThread
 * without holding a lock against proc_t::terminate(). When a monitored app
 * exits (or is sent SIGTERM/SIGKILL by /cancel), a second thread polling
 * waitpid(..., WNOHANG) can observe the exit/ECHILD while the first thread is
 * still running terminate_process_group() or prep-cmd undo hooks, entering
 * proc_t::terminate() concurrently and corrupting _app_prep_it.
 *
 * Claim teardown ownership for the thread that signals or first reaps a child
 * PID, and report 0 (still running) to other threads' WNOHANG polls on that
 * PID until teardown completes.
 */
static void claim_proc_teardown_locked(pid_t pid, uint64_t now_ns) {
    if (pid <= 0) return;
    int slot = -1;
    uint64_t oldest = UINT64_MAX;
    for (int i = 0; i < PROC_OWNER_SLOTS; ++i) {
        if (proc_owners[i].pid == pid) {
            slot = i;
            break;
        }
        if (proc_owners[i].pid == 0 || now_ns >= proc_owners[i].until_ns) {
            slot = i;
            oldest = 0;
        } else if (proc_owners[i].until_ns < oldest) {
            oldest = proc_owners[i].until_ns;
            slot = i;
        }
    }
    if (slot < 0) slot = 0;
    proc_owners[slot].pid = pid;
    proc_owners[slot].thread = pthread_self();
    proc_owners[slot].until_ns = now_ns + PROC_OWNER_HOLD_NS;
}

static int proc_owned_by_other_locked(pid_t pid, uint64_t now_ns) {
    if (pid <= 0) return 0;
    for (int i = 0; i < PROC_OWNER_SLOTS; ++i) {
        if (proc_owners[i].pid == pid) {
            if (now_ns < proc_owners[i].until_ns)
                return !pthread_equal(pthread_self(), proc_owners[i].thread);
            proc_owners[i].pid = 0;
            proc_owners[i].until_ns = 0;
        }
    }
    return 0;
}

int kill(pid_t pid, int sig) {
    static int (*real_kill)(pid_t, int);
    if (!real_kill) real_kill = dlsym(RTLD_NEXT, "kill");
    if (!real_kill) { errno = ENOSYS; return -1; }
    if (enabled && (sig == SIGTERM || sig == SIGKILL) && pid != 0 && pid != -1) {
        pid_t target = pid < 0 ? -pid : pid;
        int saved_errno = errno;
        pthread_mutex_lock(&proc_race_mutex);
        claim_proc_teardown_locked(target, monotonic_ns());
        pthread_mutex_unlock(&proc_race_mutex);
        errno = saved_errno;
    }
    return real_kill(pid, sig);
}

int killpg(int pgrp, int sig) {
    static int (*real_killpg)(int, int);
    if (!real_killpg) real_killpg = dlsym(RTLD_NEXT, "killpg");
    if (!real_killpg) { errno = ENOSYS; return -1; }
    if (enabled && pgrp > 0 && (sig == SIGTERM || sig == SIGKILL)) {
        int saved_errno = errno;
        pthread_mutex_lock(&proc_race_mutex);
        claim_proc_teardown_locked((pid_t)pgrp, monotonic_ns());
        pthread_mutex_unlock(&proc_race_mutex);
        errno = saved_errno;
    }
    return real_killpg(pgrp, sig);
}

pid_t waitpid(pid_t pid, int *wstatus, int options) {
    static pid_t (*real_waitpid)(pid_t, int *, int);
    if (!real_waitpid) real_waitpid = dlsym(RTLD_NEXT, "waitpid");
    if (!real_waitpid) { errno = ENOSYS; return -1; }
    if (enabled && (options & WNOHANG) != 0 && (pid > 0 || pid < -1)) {
        pid_t target = pid < 0 ? -pid : pid;
        uint64_t now_ns = monotonic_ns();
        pthread_mutex_lock(&proc_race_mutex);
        int blocked = proc_owned_by_other_locked(target, now_ns);
        pthread_mutex_unlock(&proc_race_mutex);
        if (blocked) return 0;

        pid_t res = real_waitpid(pid, wstatus, options);
        if (res > 0) {
            int saved_errno = errno;
            pthread_mutex_lock(&proc_race_mutex);
            claim_proc_teardown_locked(res, monotonic_ns());
            if (target != res) claim_proc_teardown_locked(target, monotonic_ns());
            pthread_mutex_unlock(&proc_race_mutex);
            errno = saved_errno;
        }
        return res;
    }
    return real_waitpid(pid, wstatus, options);
}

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

static struct xbox_chord_state *find_xbox_slot_locked(int fd);
static struct xbox_chord_state *alloc_xbox_slot_locked(int fd);
static void reset_xbox_slot_locked(struct xbox_chord_state *s, int deactivate);
static void ensure_chord_thread_locked(void);

static int starts_with(const char *s, const char *prefix) {
    return s && prefix && !strncmp(s, prefix, strlen(prefix));
}

static int classify_uinput_device(const struct libevdev *dev, const char *name) {
    if (!name) return ROUTE_NONE;
    if (!strcmp(name, "libvirtualhid Keyboard") || starts_with(name, "Keyboard passthrough"))
        return ROUTE_KBD;
    if (!strcmp(name, "libvirtualhid Mouse (Absolute)") ||
        (starts_with(name, "Mouse passthrough") &&
         (strstr(name, "(absolute)") || strstr(name, "(Absolute)"))))
        return ROUTE_ABS_MOUSE;
    if (!strcmp(name, "libvirtualhid Mouse") || starts_with(name, "Mouse passthrough"))
        return ROUTE_REL_MOUSE;
    if (!strcmp(name, "libvirtualhid Touchscreen") || starts_with(name, "Touch passthrough"))
        return ROUTE_TOUCHSCREEN;
    if (!strcmp(name, "libvirtualhid Pen Tablet") || starts_with(name, "Pen passthrough"))
        return ROUTE_PEN_TABLET;
    if (screenshot_chord_enabled &&
        (starts_with(name, "Sunshine X-Box One (virtual) pad") ||
         starts_with(name, "Sunshine Nintendo (virtual) pad") ||
         (dev && libevdev_get_id_vendor(dev) == 0x045e &&
          libevdev_has_event_code(dev, EV_KEY, BTN_SELECT) &&
          libevdev_has_event_code(dev, EV_KEY, BTN_TR) &&
          libevdev_has_event_code(dev, EV_KEY, BTN_MODE))))
        return ROUTE_EVDEV_XBOX;
    return ROUTE_NONE;
}

int libevdev_uinput_create_from_device(const struct libevdev *dev, int fd,
                                       struct libevdev_uinput **out) {
    static int (*real_create)(const struct libevdev *, int, struct libevdev_uinput **);
    if (!real_create) real_create = dlsym(RTLD_NEXT, "libevdev_uinput_create_from_device");
    if (!real_create) return -ENOSYS;
    int result = real_create(dev, fd, out);
    int real_fd = (fd == LIBEVDEV_UINPUT_OPEN_MANAGED && out && *out)
                      ? libevdev_uinput_get_fd(*out)
                      : fd;
    if (!result && enabled && real_fd >= 0 && real_fd < MAXFD) {
        const char *name = libevdev_get_name(dev);
        if (!name) return result;
        int kind = classify_uinput_device(dev, name);
        if (kind == ROUTE_EVDEV_XBOX) {
            pthread_mutex_lock(&mutex);
            struct xbox_chord_state *s = alloc_xbox_slot_locked(real_fd);
            s->is_evdev = 1;
            ensure_chord_thread_locked();
            atomic_store(&routes[real_fd], ROUTE_EVDEV_XBOX);
            fprintf(stderr,
                    "[gamescope-input] Gamepad screenshot/Guide helper active on %s (evdev fd=%d vendor=0x%04x product=0x%04x)\n",
                    name, real_fd,
                    (unsigned)libevdev_get_id_vendor(dev),
                    (unsigned)libevdev_get_id_product(dev));
            pthread_mutex_unlock(&mutex);
            return result;
        }
        if (kind == ROUTE_ABS_MOUSE || kind == ROUTE_PEN_TABLET) {
            const struct input_absinfo *x = libevdev_get_abs_info(dev, ABS_X);
            const struct input_absinfo *y = libevdev_get_abs_info(dev, ABS_Y);
            absolute[real_fd] = (struct absolute_state){
                .min_x = x ? x->minimum : 0, .max_x = x ? x->maximum : 65535,
                .min_y = y ? y->minimum : 0, .max_y = y ? y->maximum : 65535,
                .x = x ? x->value : 0, .y = y ? y->value : 0,
                .primary_slot = -1,
            };
        } else if (kind == ROUTE_TOUCHSCREEN) {
            const struct input_absinfo *x = libevdev_get_abs_info(dev, ABS_MT_POSITION_X);
            const struct input_absinfo *y = libevdev_get_abs_info(dev, ABS_MT_POSITION_Y);
            if (!x) x = libevdev_get_abs_info(dev, ABS_X);
            if (!y) y = libevdev_get_abs_info(dev, ABS_Y);
            absolute[real_fd] = (struct absolute_state){
                .min_x = x ? x->minimum : 0, .max_x = x ? x->maximum : 65535,
                .min_y = y ? y->minimum : 0, .max_y = y ? y->maximum : 65535,
                .x = x ? x->value : 0, .y = y ? y->value : 0,
                .primary_slot = -1,
            };
        } else if (kind) {
            memset(&absolute[real_fd], 0, sizeof(absolute[real_fd]));
            absolute[real_fd].primary_slot = -1;
        }
        atomic_store(&routes[real_fd], kind);
        if (kind) fprintf(stderr, "[gamescope-input] Routing %s (fd=%d) to %s\n", name, real_fd, getenv("DISPLAY"));
    }
    return result;
}

void libevdev_uinput_destroy(struct libevdev_uinput *uidev) {
    static void (*real_destroy)(struct libevdev_uinput *);
    if (!real_destroy) real_destroy = dlsym(RTLD_NEXT, "libevdev_uinput_destroy");
    int fd = uidev ? libevdev_uinput_get_fd(uidev) : -1;
    if (fd >= 0 && fd < MAXFD) {
        unsigned char prev = atomic_exchange(&routes[fd], ROUTE_NONE);
        if (prev == ROUTE_UHID_XBOX || prev == ROUTE_EVDEV_XBOX) {
            pthread_mutex_lock(&mutex);
            struct xbox_chord_state *s = find_xbox_slot_locked(fd);
            if (s) {
                reset_xbox_slot_locked(s, 1);
                if (chord_cond_init) pthread_cond_signal(&chord_cond);
            }
            pthread_mutex_unlock(&mutex);
        }
    }
    if (real_destroy) real_destroy(uidev);
}

static uint32_t current_generation(void) {
    if (!capture_mode || capture_mode_size < 64) return 0;
    uint32_t gen;
    memcpy(&gen, (const void *)(capture_mode + 4), sizeof(gen));
    return gen;
}

static const char *target_display_name(char buf[56]) {
    if (capture_mode && capture_mode_size >= 64) {
        memcpy(buf, (const void *)(capture_mode + 8), 55);
        buf[55] = '\0';
        if (buf[0] != '\0') return buf;
    }
    return getenv("DISPLAY");
}

static xcb_atom_t intern_atom_sync(xcb_connection_t *c, const char *name) {
    xcb_intern_atom_cookie_t ck = xcb_intern_atom(c, 0, (uint16_t)strlen(name), name);
    xcb_intern_atom_reply_t *rep = xcb_intern_atom_reply(c, ck, NULL);
    xcb_atom_t atom = rep ? rep->atom : XCB_NONE;
    free(rep);
    return atom;
}

static int get_cardinal_prop(xcb_connection_t *c, xcb_window_t w, xcb_atom_t prop, uint32_t *out) {
    if (!c || w == XCB_NONE || prop == XCB_NONE) return 0;
    xcb_get_property_cookie_t ck = xcb_get_property(c, 0, w, prop, XCB_ATOM_CARDINAL, 0, 1);
    xcb_get_property_reply_t *rep = xcb_get_property_reply(c, ck, NULL);
    int ok = 0;
    if (rep && rep->format == 32 && xcb_get_property_value_length(rep) >= 4) {
        memcpy(out, xcb_get_property_value(rep), 4);
        ok = 1;
    }
    free(rep);
    return ok;
}

static void sync_pointer_to_surface(uint64_t now_ns) {
    if (!conn || root_win == XCB_NONE) return;
    xcb_query_pointer_cookie_t ck = xcb_query_pointer(conn, root_win);
    xcb_query_pointer_reply_t *qp = xcb_query_pointer_reply(conn, ck, NULL);
    if (qp) {
        int max_sx = win_w > 0 ? win_w - 1 : 0;
        int max_sy = win_h > 0 ? win_h - 1 : 0;
        cursor_surf_x = clamp_int((int)qp->root_x - win_x, 0, max_sx);
        cursor_surf_y = clamp_int((int)qp->root_y - win_y, 0, max_sy);
        cursor_pos_valid = 1;
        last_ptr_sync_ns = now_ns;
        free(qp);
    }
}

static void refresh_cursor_image(void) {
    cursor_dirty = 0;
    if (!conn || !xfixes_first_event) return;
    xcb_xfixes_get_cursor_image_cookie_t ck = xcb_xfixes_get_cursor_image(conn);
    xcb_xfixes_get_cursor_image_reply_t *rep = xcb_xfixes_get_cursor_image_reply(conn, ck, NULL);
    if (!rep) return;

    int rw = rep->width;
    int rh = rep->height;
    int len = xcb_xfixes_get_cursor_image_cursor_image_length(rep);
    const uint32_t *src = xcb_xfixes_get_cursor_image_cursor_image(rep);
    if (rw <= 0 || rh <= 0 || !src || len < rw * rh) {
        cur_w = 0;
        cur_h = 0;
        cur_has_alpha = 0;
        free(rep);
        return;
    }

    int cw = rw < CUR_MAX_DIM ? rw : CUR_MAX_DIM;
    int ch = rh < CUR_MAX_DIM ? rh : CUR_MAX_DIM;
    int has_alpha = 0;
    for (int y = 0; y < ch; ++y) {
        for (int x = 0; x < cw; ++x) {
            uint32_t px = src[y * rw + x];
            cur_pixels[y * cw + x] = px;
            if (px & 0xff000000u) has_alpha = 1;
        }
    }
    cur_w = cw;
    cur_h = ch;
    cur_xhot = clamp_int(rep->xhot, 0, cw > 0 ? cw - 1 : 0);
    cur_yhot = clamp_int(rep->yhot, 0, ch > 0 ? ch - 1 : 0);
    cur_has_alpha = has_alpha;
    free(rep);
}

static xcb_window_t walk_to_top_level(xcb_connection_t *c, xcb_window_t w) {
    xcb_window_t cur = w;
    for (int depth = 0; depth < 16 && cur != XCB_NONE && cur != root_win; ++depth) {
        xcb_query_tree_cookie_t ck = xcb_query_tree(c, cur);
        xcb_query_tree_reply_t *rep = xcb_query_tree_reply(c, ck, NULL);
        if (!rep) break;
        xcb_window_t parent = rep->parent;
        free(rep);
        if (parent == root_win) return cur;
        if (parent == XCB_NONE) break;
        cur = parent;
    }
    return cur;
}

static void refresh_focus_geometry(uint64_t now_ns) {
    focus_dirty = 0;
    last_focus_check_ns = now_ns;
    if (!conn || root_win == XCB_NONE) return;

    xcb_window_t target = XCB_NONE;
    xcb_get_input_focus_reply_t *frep = xcb_get_input_focus_reply(conn, xcb_get_input_focus(conn), NULL);
    xcb_window_t input_focus = XCB_NONE;
    if (frep) {
        if (frep->focus != XCB_NONE && frep->focus != XCB_INPUT_FOCUS_POINTER_ROOT && frep->focus != root_win)
            input_focus = frep->focus;
        free(frep);
    }

    uint32_t ov = 0;
    if (input_focus != XCB_NONE && get_cardinal_prop(conn, input_focus, atom_steam_overlay, &ov) && ov != 0) {
        target = input_focus;
    } else {
        uint32_t gw = 0;
        if (get_cardinal_prop(conn, root_win, atom_gs_focused, &gw) && gw != 0)
            target = (xcb_window_t)gw;
        else if (input_focus != XCB_NONE)
            target = walk_to_top_level(conn, input_focus);
    }

    if (target != XCB_NONE && target != root_win) {
        xcb_get_geometry_cookie_t gck = xcb_get_geometry(conn, target);
        xcb_translate_coordinates_cookie_t tck = xcb_translate_coordinates(conn, target, root_win, 0, 0);
        xcb_get_geometry_reply_t *grep = xcb_get_geometry_reply(conn, gck, NULL);
        xcb_translate_coordinates_reply_t *trep = xcb_translate_coordinates_reply(conn, tck, NULL);
        if (grep && grep->width > 0 && grep->height > 0) {
            int window_changed = (target != focused_win);
            win_w = grep->width;
            win_h = grep->height;
            win_x = trep ? trep->dst_x : grep->x;
            win_y = trep ? trep->dst_y : grep->y;
            if (window_changed) {
                uint32_t mask = XCB_EVENT_MASK_STRUCTURE_NOTIFY;
                xcb_change_window_attributes(conn, target, XCB_CW_EVENT_MASK, &mask);
                focused_win = target;
                sync_pointer_to_surface(now_ns);
            }
            free(grep);
            free(trep);
            return;
        }
        free(grep);
        free(trep);
    }

    int reset = (focused_win != XCB_NONE || win_w != root_w || win_h != root_h);
    focused_win = XCB_NONE;
    win_x = 0;
    win_y = 0;
    win_w = root_w > 0 ? root_w : 1;
    win_h = root_h > 0 ? root_h : 1;
    if (reset) sync_pointer_to_surface(now_ns);
}

static void drain_xcb_events(void) {
    if (!conn) return;
    xcb_generic_event_t *ev;
    while ((ev = xcb_poll_for_event(conn)) != NULL) {
        uint8_t type = ev->response_type & ~0x80;
        if (type == XCB_PROPERTY_NOTIFY) {
            xcb_property_notify_event_t *pe = (xcb_property_notify_event_t *)ev;
            if (pe->window == root_win &&
                (pe->atom == atom_gs_focused || pe->atom == atom_net_active))
                focus_dirty = 1;
        } else if (type == XCB_CONFIGURE_NOTIFY) {
            xcb_configure_notify_event_t *ce = (xcb_configure_notify_event_t *)ev;
            if (focused_win != XCB_NONE && ce->window == focused_win && ce->width > 0 && ce->height > 0) {
                win_x = ce->x;
                win_y = ce->y;
                win_w = ce->width;
                win_h = ce->height;
            }
        } else if (xfixes_first_event && type == (uint8_t)(xfixes_first_event + XCB_XFIXES_CURSOR_NOTIFY)) {
            cursor_dirty = 1;
        }
        free(ev);
    }
}

static void ensure_focus_fresh(uint64_t now_ns) {
    drain_xcb_events();
    if (focus_dirty || (now_ns - last_focus_check_ns > 200000000ULL))
        refresh_focus_geometry(now_ns);
}

static void drop_xcb(void) {
    if (!conn) return;
    xcb_disconnect(conn);
    conn = NULL;
    root_win = XCB_NONE;
    root_w = 0;
    root_h = 0;
    xfixes_first_event = 0;
    focused_win = XCB_NONE;
    win_x = 0;
    win_y = 0;
    win_w = 0;
    win_h = 0;
    focus_dirty = 0;
    cursor_dirty = 0;
    cur_w = 0;
    cur_h = 0;
    cur_has_alpha = 0;
    cursor_pos_valid = 0;
    last_focus_check_ns = 0;
    last_ptr_sync_ns = 0;
    active_display_name[0] = '\0';
}

static int open_xcb(void) {
    char wanted_buf[56];
    const char *wanted = target_display_name(wanted_buf);
    uint32_t gen = current_generation();
    if (conn) {
        if (gen != display_generation ||
            (wanted && strcmp(wanted, active_display_name) != 0) ||
            xcb_connection_has_error(conn) != 0) {
            drop_xcb();
        } else {
            return 1;
        }
    }
    if (!wanted || !wanted[0]) return 0;

    xcb_connection_t *c = xcb_connect(wanted, NULL);
    if (!c || xcb_connection_has_error(c)) {
        if (c) xcb_disconnect(c);
        return 0;
    }

    const xcb_setup_t *setup = xcb_get_setup(c);
    xcb_screen_iterator_t it = xcb_setup_roots_iterator(setup);
    if (it.rem <= 0 || !it.data) {
        xcb_disconnect(c);
        return 0;
    }

    xcb_test_get_version_cookie_t xt_ck = xcb_test_get_version(c, XCB_TEST_MAJOR_VERSION, XCB_TEST_MINOR_VERSION);
    xcb_test_get_version_reply_t *xt_rep = xcb_test_get_version_reply(c, xt_ck, NULL);
    if (!xt_rep) {
        xcb_disconnect(c);
        return 0;
    }
    free(xt_rep);
    xcb_test_grab_control(c, 1);

    conn = c;
    root_win = it.data->root;
    root_w = it.data->width_in_pixels;
    root_h = it.data->height_in_pixels;
    win_w = root_w > 0 ? root_w : 1;
    win_h = root_h > 0 ? root_h : 1;

    atom_gs_focused = intern_atom_sync(c, "GAMESCOPE_FOCUSED_WINDOW");
    atom_net_active = intern_atom_sync(c, "_NET_ACTIVE_WINDOW");
    atom_steam_overlay = intern_atom_sync(c, "STEAM_OVERLAY");
    atom_cursor_visible = intern_atom_sync(c, "GAMESCOPE_CURSOR_VISIBLE_FEEDBACK");

    uint32_t root_mask = XCB_EVENT_MASK_PROPERTY_CHANGE;
    xcb_change_window_attributes(c, root_win, XCB_CW_EVENT_MASK, &root_mask);

    const xcb_query_extension_reply_t *xf_ext = xcb_get_extension_data(c, &xcb_xfixes_id);
    if (xf_ext && xf_ext->present) {
        xcb_xfixes_query_version_cookie_t vck = xcb_xfixes_query_version(c, 4, 0);
        xcb_xfixes_query_version_reply_t *vrep = xcb_xfixes_query_version_reply(c, vck, NULL);
        if (vrep) {
            xfixes_first_event = xf_ext->first_event;
            xcb_xfixes_select_cursor_input(c, root_win, XCB_XFIXES_CURSOR_NOTIFY_MASK_DISPLAY_CURSOR);
            free(vrep);
        }
    }

    if (xcb_connection_has_error(c)) {
        drop_xcb();
        return 0;
    }

    display_generation = gen;
    snprintf(active_display_name, sizeof(active_display_name), "%s", wanted);

    uint64_t now_ns = monotonic_ns();
    refresh_focus_geometry(now_ns);
    if (!cursor_pos_valid) sync_pointer_to_surface(now_ns);
    refresh_cursor_image();
    return 1;
}

static void button(unsigned int n, int down) {
    xcb_test_fake_input(conn, down ? XCB_BUTTON_PRESS : XCB_BUTTON_RELEASE,
                        (uint8_t)n, XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
}

static void send_f12_key(int down) {
    if (down && desktop_mode()) return;
    if (!open_xcb()) return;
    drain_xcb_events();
    xcb_test_fake_input(conn, down ? XCB_KEY_PRESS : XCB_KEY_RELEASE,
                        (uint8_t)(KEY_F12 + 8), XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
    if (xcb_flush(conn) <= 0 || xcb_connection_has_error(conn) != 0) {
        drop_xcb();
        if (open_xcb()) {
            xcb_test_fake_input(conn, down ? XCB_KEY_PRESS : XCB_KEY_RELEASE,
                                (uint8_t)(KEY_F12 + 8), XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
            xcb_flush(conn);
        }
    }
    if (down) {
        fprintf(stderr, "[gamescope-input] View+RB chord -> triggered Steam screenshot (F12)\n");
    }
}

static void reset_xbox_slot_locked(struct xbox_chord_state *s, int deactivate) {
    if (s->f12_down) {
        send_f12_key(0);
        s->f12_down = 0;
    }
    s->phys_view = 0;
    s->phys_rb = 0;
    s->phys_guide = 0;
    s->out_view = 0;
    s->out_rb = 0;
    s->out_guide = 0;
    s->raw_other_mask = 0;
    memset(s->raw_abs, 0, sizeof(s->raw_abs));
    s->view_pending = 0;
    s->chord_active = 0;
    s->suppress_view = 0;
    s->suppress_rb = 0;
    s->suppress_guide = 0;
    s->rb_down_ns = 0;
    s->view_down_ns = 0;
    s->last_long_view_up_ns = 0;
    s->view_flush_due_ns = 0;
    s->tap_rel_due_ns = 0;
    s->synth_guide_due_ns = 0;
    s->has_last_ev = 0;
    if (deactivate) {
        s->active = 0;
        s->is_evdev = 0;
        s->fd = -1;
    }
}

static struct xbox_chord_state *find_xbox_slot_locked(int fd) {
    for (int i = 0; i < MAX_XBOX_SLOTS; ++i) {
        if (xbox_slots[i].active && xbox_slots[i].fd == fd)
            return &xbox_slots[i];
    }
    return NULL;
}

static struct xbox_chord_state *alloc_xbox_slot_locked(int fd) {
    struct xbox_chord_state *s = find_xbox_slot_locked(fd);
    if (!s) {
        for (int i = 0; i < MAX_XBOX_SLOTS; ++i) {
            if (!xbox_slots[i].active) {
                s = &xbox_slots[i];
                break;
            }
        }
    }
    if (!s) {
        s = &xbox_slots[0];
        if (s->fd >= 0 && s->fd < MAXFD) atomic_store(&routes[s->fd], ROUTE_NONE);
    }
    reset_xbox_slot_locked(s, 1);
    s->fd = fd;
    s->active = 1;
    return s;
}

static void set_clean_xbox_report(struct uhid_event *ev, uint8_t b15_flags) {
    ev->type = UHID_INPUT2;
    uint16_t sz = ev->u.input2.size;
    if (sz < 16 || sz > 17) {
        sz = 17;
        ev->u.input2.size = 17;
    }
    ev->u.input2.data[0] = XBOX_REP_ID;
    for (int off = 1; off <= 7; off += 2) {
        ev->u.input2.data[off] = 0x00u;
        ev->u.input2.data[off + 1] = 0x80u;
    }
    memset(&ev->u.input2.data[9], 0, 6);
    ev->u.input2.data[15] = b15_flags;
    if (sz >= 17) ev->u.input2.data[16] = 0x00u;
}

static void clamp_guide_stick_drift(struct uhid_event *ev) {
    for (int off = 1; off <= 7; off += 2) {
        uint16_t v = (uint16_t)ev->u.input2.data[off] |
                     ((uint16_t)ev->u.input2.data[off + 1] << 8);
        int diff = (int)v - 0x8000;
        if (diff >= -GUIDE_STICK_DEADZONE && diff <= GUIDE_STICK_DEADZONE) {
            ev->u.input2.data[off] = 0x00u;
            ev->u.input2.data[off + 1] = 0x80u;
        }
    }
}

static void write_evdev_raw(int fd, uint16_t type, uint16_t code, int32_t value) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = type;
    ev.code = code;
    ev.value = value;
    ssize_t wr = syscall(SYS_write, fd, &ev, sizeof(ev));
    (void)wr;
}

static int evdev_set_btn(struct xbox_chord_state *s, uint16_t code, int *out_flag, int want) {
    if (*out_flag == want) return 0;
    *out_flag = want;
    write_evdev_raw(s->fd, EV_KEY, code, want ? 1 : 0);
    return 1;
}

static void evdev_zero_axes_for_guide(struct xbox_chord_state *s, int only_deadzone) {
    static const uint16_t stick_codes[4] = {ABS_X, ABS_Y, ABS_RX, ABS_RY};
    for (int i = 0; i < 4; ++i) {
        int v = s->raw_abs[i];
        if (!only_deadzone || (v >= -GUIDE_STICK_DEADZONE && v <= GUIDE_STICK_DEADZONE)) {
            write_evdev_raw(s->fd, EV_ABS, stick_codes[i], 0);
        }
    }
    if (!only_deadzone) {
        write_evdev_raw(s->fd, EV_ABS, ABS_Z, 0);
        write_evdev_raw(s->fd, EV_ABS, ABS_RZ, 0);
        write_evdev_raw(s->fd, EV_ABS, ABS_HAT0X, 0);
        write_evdev_raw(s->fd, EV_ABS, ABS_HAT0Y, 0);
    }
}

static void evdev_emit_clean_guide(struct xbox_chord_state *s, int down) {
    if (down) {
        evdev_zero_axes_for_guide(s, 0);
        evdev_set_btn(s, BTN_SELECT, &s->out_view, 0);
        evdev_set_btn(s, BTN_TR, &s->out_rb, 0);
        evdev_set_btn(s, BTN_MODE, &s->out_guide, 0);
        write_evdev_raw(s->fd, EV_SYN, SYN_REPORT, 0);
        evdev_set_btn(s, BTN_MODE, &s->out_guide, 1);
        write_evdev_raw(s->fd, EV_SYN, SYN_REPORT, 0);
    } else {
        if (evdev_set_btn(s, BTN_MODE, &s->out_guide, 0)) {
            write_evdev_raw(s->fd, EV_SYN, SYN_REPORT, 0);
        }
    }
}

static int evdev_other_btn_bit(uint16_t code) {
    switch (code) {
        case BTN_SOUTH: return 0;
        case BTN_EAST: return 1;
        case BTN_NORTH: return 2;
        case BTN_WEST: return 3;
        case BTN_TL: return 4;
        case BTN_START: return 5;
        case BTN_THUMBL: return 6;
        case BTN_THUMBR: return 7;
        default: return -1;
    }
}

static int evdev_abs_index(uint16_t code) {
    switch (code) {
        case ABS_X: return 0;
        case ABS_Y: return 1;
        case ABS_RX: return 2;
        case ABS_RY: return 3;
        case ABS_Z: return 4;
        case ABS_RZ: return 5;
        default: return -1;
    }
}

static void process_evdev_xbox_event(struct xbox_chord_state *s, const struct input_event *in_ev, uint64_t now_ns) {
    if (in_ev->type == EV_ABS) {
        int idx = evdev_abs_index(in_ev->code);
        if (idx >= 0) s->raw_abs[idx] = in_ev->value;
    }

    if (s->synth_guide_due_ns != 0) {
        if (in_ev->type == EV_KEY) {
            int down = in_ev->value != 0;
            if (in_ev->code == BTN_SELECT) {
                s->phys_view = down;
                if (!down) s->suppress_view = 0;
            } else if (in_ev->code == BTN_TR) {
                s->phys_rb = down;
                if (!down) s->suppress_rb = 0;
            } else if (in_ev->code == BTN_MODE) {
                s->phys_guide = down;
                if (!down) s->suppress_guide = 0;
            } else {
                int bit = evdev_other_btn_bit(in_ev->code);
                if (bit >= 0) {
                    if (down) s->raw_other_mask |= (uint16_t)(1u << bit);
                    else s->raw_other_mask &= (uint16_t)~(1u << bit);
                }
            }
        }
        if (now_ns < s->synth_guide_due_ns) {
            return;
        }
        s->synth_guide_due_ns = 0;
        evdev_emit_clean_guide(s, 0);
        if (in_ev->type == EV_KEY && in_ev->code == BTN_MODE) return;
    }

    if (in_ev->type == EV_KEY && in_ev->code == BTN_SELECT) {
        int raw_view = in_ev->value != 0;
        int view_rising = raw_view && !s->phys_view;
        int view_falling = !raw_view && s->phys_view;
        s->phys_view = raw_view;
        if (view_rising) {
            s->view_down_ns = now_ns;
            s->last_long_view_up_ns = 0;
        } else if (view_falling) {
            if (!s->chord_active && !s->suppress_view && s->view_down_ns != 0 &&
                (now_ns - s->view_down_ns >= SYNTH_GUIDE_MIN_VIEW_NS)) {
                s->last_long_view_up_ns = now_ns;
            } else {
                s->last_long_view_up_ns = 0;
            }
            s->view_down_ns = 0;
        }
        if (!raw_view) s->suppress_view = 0;

        if (!s->chord_active && raw_view && s->phys_rb && !s->suppress_view && !s->suppress_rb &&
            view_rising && (now_ns - s->rb_down_ns <= RB_EARLY_SLOP_NS)) {
            s->view_pending = 0;
            s->view_flush_due_ns = 0;
            s->tap_rel_due_ns = 0;
            s->view_down_ns = 0;
            s->last_long_view_up_ns = 0;
            s->chord_active = 1;
            s->suppress_view = 1;
            s->suppress_rb = 1;
            int ch = evdev_set_btn(s, BTN_TR, &s->out_rb, 0) |
                     evdev_set_btn(s, BTN_SELECT, &s->out_view, 0);
            if (ch) write_evdev_raw(s->fd, EV_SYN, SYN_REPORT, 0);
            if (!s->f12_down) {
                send_f12_key(1);
                s->f12_down = 1;
            }
            return;
        }
        if (s->chord_active) {
            if (!raw_view) {
                s->chord_active = 0;
                if (s->f12_down) {
                    send_f12_key(0);
                    s->f12_down = 0;
                }
            }
            return;
        }
        if (view_rising) {
            s->tap_rel_due_ns = 0;
            if (s->phys_rb || s->raw_other_mask || s->phys_guide) {
                s->view_pending = 0;
                s->view_flush_due_ns = 0;
                evdev_set_btn(s, BTN_SELECT, &s->out_view, 1);
            } else {
                s->view_pending = 1;
                s->view_flush_due_ns = now_ns + VIEW_HOLD_FLUSH_NS;
                if (chord_cond_init) pthread_cond_signal(&chord_cond);
            }
        } else if (view_falling) {
            if (s->view_pending) {
                s->view_pending = 0;
                s->view_flush_due_ns = 0;
                if (evdev_set_btn(s, BTN_SELECT, &s->out_view, 1))
                    write_evdev_raw(s->fd, EV_SYN, SYN_REPORT, 0);
                s->tap_rel_due_ns = now_ns + VIEW_TAP_HOLD_NS;
                if (chord_cond_init) pthread_cond_signal(&chord_cond);
            } else if (!s->tap_rel_due_ns) {
                evdev_set_btn(s, BTN_SELECT, &s->out_view, 0);
            }
        }
        return;
    }

    if (in_ev->type == EV_KEY && in_ev->code == BTN_TR) {
        int raw_rb = in_ev->value != 0;
        int rb_rising = raw_rb && !s->phys_rb;
        s->phys_rb = raw_rb;
        if (rb_rising) s->rb_down_ns = now_ns;
        if (!raw_rb) s->suppress_rb = 0;

        if (!s->chord_active && s->phys_view && raw_rb && !s->suppress_view && !s->suppress_rb &&
            rb_rising && s->view_pending) {
            s->view_pending = 0;
            s->view_flush_due_ns = 0;
            s->tap_rel_due_ns = 0;
            s->view_down_ns = 0;
            s->last_long_view_up_ns = 0;
            s->chord_active = 1;
            s->suppress_view = 1;
            s->suppress_rb = 1;
            if (!s->f12_down) {
                send_f12_key(1);
                s->f12_down = 1;
            }
            return;
        }
        if (s->chord_active) {
            if (!raw_rb) {
                s->chord_active = 0;
                if (s->f12_down) {
                    send_f12_key(0);
                    s->f12_down = 0;
                }
            }
            return;
        }
        if (!s->suppress_rb) {
            evdev_set_btn(s, BTN_TR, &s->out_rb, raw_rb);
        }
        return;
    }

    if (in_ev->type == EV_KEY && in_ev->code == BTN_MODE) {
        int raw_guide = in_ev->value != 0;
        int guide_rising = raw_guide && !s->phys_guide;
        s->phys_guide = raw_guide;
        if (!raw_guide) s->suppress_guide = 0;

        if (guide_rising && (s->chord_active || s->suppress_rb)) {
            s->suppress_guide = 1;
            return;
        }
        if (guide_rising && !s->chord_active && !s->suppress_rb &&
            s->last_long_view_up_ns != 0 &&
            (now_ns - s->last_long_view_up_ns <= SYNTH_GUIDE_WINDOW_NS)) {
            s->last_long_view_up_ns = 0;
            s->view_pending = 0;
            s->view_flush_due_ns = 0;
            s->tap_rel_due_ns = 0;
            evdev_emit_clean_guide(s, 1);
            s->synth_guide_due_ns = now_ns + SYNTH_GUIDE_HOLD_NS;
            s->suppress_guide = 1;
            if (chord_cond_init) pthread_cond_signal(&chord_cond);
            fprintf(stderr, "[gamescope-input] Long-press View -> clean Steam Guide pulse (evdev)\n");
            return;
        }
        if (!s->suppress_guide) {
            if (raw_guide) {
                if (s->view_pending) {
                    s->view_pending = 0;
                    s->view_flush_due_ns = 0;
                }
                evdev_zero_axes_for_guide(s, 1);
                evdev_set_btn(s, BTN_MODE, &s->out_guide, 1);
            } else {
                evdev_set_btn(s, BTN_MODE, &s->out_guide, 0);
            }
        }
        return;
    }

    if (in_ev->type == EV_KEY) {
        int bit = evdev_other_btn_bit(in_ev->code);
        if (bit >= 0) {
            if (in_ev->value != 0) s->raw_other_mask |= (uint16_t)(1u << bit);
            else s->raw_other_mask &= (uint16_t)~(1u << bit);
            if (in_ev->value != 0 && s->view_pending) {
                s->view_pending = 0;
                s->view_flush_due_ns = 0;
                evdev_set_btn(s, BTN_SELECT, &s->out_view, 1);
            }
        }
        write_evdev_raw(s->fd, in_ev->type, in_ev->code, in_ev->value);
        return;
    }

    if (in_ev->type == EV_ABS) {
        int32_t val = in_ev->value;
        int idx = evdev_abs_index(in_ev->code);
        if (s->out_guide && idx >= 0 && idx < 4 &&
            val >= -GUIDE_STICK_DEADZONE && val <= GUIDE_STICK_DEADZONE) {
            val = 0;
        }
        write_evdev_raw(s->fd, in_ev->type, in_ev->code, val);
        return;
    }

    write_evdev_raw(s->fd, in_ev->type, in_ev->code, in_ev->value);
}

static void *chord_timer_main(void *arg) {
    (void)arg;
    pthread_mutex_lock(&mutex);
    while (!chord_stop) {
        uint64_t now_ns = monotonic_ns();
        uint64_t next_due = 0;
        for (int i = 0; i < MAX_XBOX_SLOTS; ++i) {
            struct xbox_chord_state *s = &xbox_slots[i];
            if (!s->active || s->fd < 0) continue;
            unsigned char rkind = atomic_load(&routes[s->fd]);
            if (rkind != ROUTE_UHID_XBOX && rkind != ROUTE_EVDEV_XBOX) continue;
            if (s->synth_guide_due_ns) {
                if (now_ns >= s->synth_guide_due_ns) {
                    s->synth_guide_due_ns = 0;
                    if (!desktop_mode()) {
                        if (s->is_evdev) {
                            evdev_emit_clean_guide(s, 0);
                        } else if (s->has_last_ev) {
                            struct uhid_event rel_ev = s->last_ev;
                            set_clean_xbox_report(&rel_ev, 0x00u);
                            ssize_t wr = syscall(SYS_write, s->fd, &rel_ev, sizeof(rel_ev));
                            (void)wr;
                        }
                    }
                } else if (!next_due || s->synth_guide_due_ns < next_due) {
                    next_due = s->synth_guide_due_ns;
                }
            }
            if (s->view_pending && s->view_flush_due_ns) {
                if (now_ns >= s->view_flush_due_ns) {
                    s->view_pending = 0;
                    s->view_flush_due_ns = 0;
                    if (!s->synth_guide_due_ns && s->phys_view &&
                        !s->suppress_view && !desktop_mode()) {
                        if (s->is_evdev) {
                            if (evdev_set_btn(s, BTN_SELECT, &s->out_view, 1))
                                write_evdev_raw(s->fd, EV_SYN, SYN_REPORT, 0);
                        } else if (s->has_last_ev) {
                            s->last_ev.u.input2.data[15] |= XBOX_B15_VIEW;
                            ssize_t wr = syscall(SYS_write, s->fd, &s->last_ev, sizeof(s->last_ev));
                            (void)wr;
                        }
                    }
                } else if (!next_due || s->view_flush_due_ns < next_due) {
                    next_due = s->view_flush_due_ns;
                }
            }
            if (s->tap_rel_due_ns) {
                if (now_ns >= s->tap_rel_due_ns) {
                    s->tap_rel_due_ns = 0;
                    if (!s->synth_guide_due_ns && !s->phys_view && !desktop_mode()) {
                        if (s->is_evdev) {
                            if (evdev_set_btn(s, BTN_SELECT, &s->out_view, 0))
                                write_evdev_raw(s->fd, EV_SYN, SYN_REPORT, 0);
                        } else if (s->has_last_ev) {
                            s->last_ev.u.input2.data[15] &= (uint8_t)~XBOX_B15_VIEW;
                            ssize_t wr = syscall(SYS_write, s->fd, &s->last_ev, sizeof(s->last_ev));
                            (void)wr;
                        }
                    }
                } else if (!next_due || s->tap_rel_due_ns < next_due) {
                    next_due = s->tap_rel_due_ns;
                }
            }
        }
        if (chord_stop) break;
        if (next_due) {
            struct timespec ts;
            ts.tv_sec = (time_t)(next_due / 1000000000ULL);
            ts.tv_nsec = (long)(next_due % 1000000000ULL);
            pthread_cond_timedwait(&chord_cond, &mutex, &ts);
        } else {
            pthread_cond_wait(&chord_cond, &mutex);
        }
    }
    pthread_mutex_unlock(&mutex);
    return NULL;
}

static void ensure_chord_thread_locked(void) {
    if (chord_thread_started || chord_stop) return;
    if (!chord_cond_init) {
        pthread_condattr_t attr;
        if (pthread_condattr_init(&attr) == 0) {
            pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
            if (pthread_cond_init(&chord_cond, &attr) == 0)
                chord_cond_init = 1;
            pthread_condattr_destroy(&attr);
        }
        if (!chord_cond_init) return;
    }
    if (pthread_create(&chord_thread, NULL, chord_timer_main, NULL) == 0)
        chord_thread_started = 1;
}

static void process_xbox_input(struct xbox_chord_state *s, struct uhid_event *ev, uint64_t now_ns) {
    uint8_t raw_b14 = ev->u.input2.data[14];
    uint8_t raw_b15 = ev->u.input2.data[15];
    int raw_view = (raw_b15 & XBOX_B15_VIEW) != 0;
    int raw_rb = (raw_b14 & XBOX_B14_RB) != 0;
    int raw_guide = (raw_b15 & XBOX_B15_GUIDE) != 0;

    int prev_view = s->phys_view;
    int prev_rb = s->phys_rb;
    int prev_guide = s->phys_guide;
    int view_rising = raw_view && !prev_view;
    int view_falling = !raw_view && prev_view;
    int rb_rising = raw_rb && !prev_rb;
    int guide_rising = raw_guide && !prev_guide;

    s->phys_view = raw_view;
    s->phys_rb = raw_rb;
    s->phys_guide = raw_guide;
    if (rb_rising) s->rb_down_ns = now_ns;
    if (view_rising) {
        s->view_down_ns = now_ns;
        s->last_long_view_up_ns = 0;
    } else if (view_falling) {
        if (!s->chord_active && !s->suppress_view && s->view_down_ns != 0 &&
            (now_ns - s->view_down_ns >= SYNTH_GUIDE_MIN_VIEW_NS)) {
            s->last_long_view_up_ns = now_ns;
        } else {
            s->last_long_view_up_ns = 0;
        }
        s->view_down_ns = 0;
    }

    if (!raw_view) s->suppress_view = 0;
    if (!raw_rb) s->suppress_rb = 0;
    if (!raw_guide) s->suppress_guide = 0;

    if (s->synth_guide_due_ns != 0) {
        s->last_ev = *ev;
        s->last_ev.u.input2.data[15] &= (uint8_t)~(XBOX_B15_VIEW | XBOX_B15_GUIDE);
        s->has_last_ev = 1;
        if (now_ns < s->synth_guide_due_ns) {
            set_clean_xbox_report(ev, XBOX_B15_GUIDE);
            return;
        }
        s->synth_guide_due_ns = 0;
        set_clean_xbox_report(ev, 0x00u);
        return;
    }

    if (guide_rising && !s->chord_active && !s->suppress_rb &&
        s->last_long_view_up_ns != 0 &&
        (now_ns - s->last_long_view_up_ns <= SYNTH_GUIDE_WINDOW_NS)) {
        s->last_long_view_up_ns = 0;
        s->view_pending = 0;
        s->view_flush_due_ns = 0;
        s->tap_rel_due_ns = 0;
        s->last_ev = *ev;
        s->last_ev.u.input2.data[15] &= (uint8_t)~(XBOX_B15_VIEW | XBOX_B15_GUIDE);
        s->has_last_ev = 1;

        struct uhid_event pre_ev = *ev;
        set_clean_xbox_report(&pre_ev, 0x00u);
        ssize_t wr = syscall(SYS_write, s->fd, &pre_ev, sizeof(pre_ev));
        (void)wr;

        s->synth_guide_due_ns = now_ns + SYNTH_GUIDE_HOLD_NS;
        s->suppress_guide = 1;
        if (chord_cond_init) pthread_cond_signal(&chord_cond);
        fprintf(stderr, "[gamescope-input] Long-press View -> clean Steam Guide pulse\n");
        set_clean_xbox_report(ev, XBOX_B15_GUIDE);
        return;
    }

    int trigger_chord = 0;
    if (!s->chord_active && raw_view && raw_rb && !s->suppress_view && !s->suppress_rb) {
        if (view_rising && (rb_rising || (now_ns - s->rb_down_ns <= RB_EARLY_SLOP_NS)))
            trigger_chord = 1;
        else if (rb_rising && s->view_pending)
            trigger_chord = 1;
    }

    int synth_tap_press = 0;
    if (s->chord_active) {
        if (!raw_view || !raw_rb) {
            s->chord_active = 0;
            if (s->f12_down) {
                send_f12_key(0);
                s->f12_down = 0;
            }
        }
    } else if (trigger_chord) {
        s->view_pending = 0;
        s->view_flush_due_ns = 0;
        s->tap_rel_due_ns = 0;
        s->view_down_ns = 0;
        s->last_long_view_up_ns = 0;
        s->chord_active = 1;
        s->suppress_view = 1;
        s->suppress_rb = 1;
        if (!s->f12_down) {
            send_f12_key(1);
            s->f12_down = 1;
        }
    } else {
        uint8_t other_b14 = raw_b14 & (uint8_t)(XBOX_B14_FACE_MASK | XBOX_B14_LB);
        uint8_t other_b15 = raw_b15 & (uint8_t)(XBOX_B15_MENU | XBOX_B15_GUIDE | XBOX_B15_THUMB_MASK);
        if (view_rising) {
            s->tap_rel_due_ns = 0;
            if (raw_rb || other_b14 || other_b15) {
                s->view_pending = 0;
                s->view_flush_due_ns = 0;
            } else {
                s->view_pending = 1;
                s->view_flush_due_ns = now_ns + VIEW_HOLD_FLUSH_NS;
                if (chord_cond_init) pthread_cond_signal(&chord_cond);
            }
        } else if (view_falling) {
            if (s->view_pending) {
                s->view_pending = 0;
                s->view_flush_due_ns = 0;
                synth_tap_press = 1;
                s->tap_rel_due_ns = now_ns + VIEW_TAP_HOLD_NS;
                if (chord_cond_init) pthread_cond_signal(&chord_cond);
            }
        } else if (s->view_pending && (other_b14 || other_b15)) {
            s->view_pending = 0;
            s->view_flush_due_ns = 0;
        }
    }

    if (guide_rising && (s->chord_active || s->suppress_rb)) {
        s->suppress_guide = 1;
    }

    uint8_t out_b14 = raw_b14;
    uint8_t out_b15 = raw_b15;
    if (s->suppress_rb) out_b14 &= (uint8_t)~XBOX_B14_RB;
    if (synth_tap_press || s->tap_rel_due_ns) {
        out_b15 |= XBOX_B15_VIEW;
    } else if (s->view_pending || s->suppress_view) {
        out_b15 &= (uint8_t)~XBOX_B15_VIEW;
    }
    if (s->suppress_guide) out_b15 &= (uint8_t)~XBOX_B15_GUIDE;
    ev->u.input2.data[14] = out_b14;
    ev->u.input2.data[15] = out_b15;
    if ((out_b15 & XBOX_B15_GUIDE) != 0) clamp_guide_stick_drift(ev);
    s->last_ev = *ev;
    s->has_last_ev = 1;
}

static double output_axis(int value, int minimum, int maximum, int pixels) {
    if (maximum <= minimum || pixels <= 1) return 0.0;
    if (value < minimum) value = minimum;
    if (value > maximum) value = maximum;
    return ((double)((long long)value - minimum) * (double)(pixels - 1)) / (double)((long long)maximum - minimum);
}

static void map_absolute_to_surface(const struct absolute_state *axis, int *out_sx, int *out_sy) {
    int fw = root_w > 0 ? root_w : 1;
    int fh = root_h > 0 ? root_h : 1;
    int sw = win_w > 0 ? win_w : fw;
    int sh = win_h > 0 ? win_h : fh;

    double out_x = output_axis(axis->x, axis->min_x, axis->max_x, fw);
    double out_y = output_axis(axis->y, axis->min_y, axis->max_y, fh);

    double sx_ratio = (double)fw / (double)sw;
    double sy_ratio = (double)fh / (double)sh;
    double scale = sx_ratio < sy_ratio ? sx_ratio : sy_ratio;
    if (scale <= 0.0) scale = 1.0;

    double off_x = ((double)fw - (double)sw * scale) * 0.5;
    double off_y = ((double)fh - (double)sh * scale) * 0.5;

    int sx = round_int((out_x - off_x) / scale);
    int sy = round_int((out_y - off_y) / scale);
    *out_sx = clamp_int(sx, 0, sw - 1);
    *out_sy = clamp_int(sy, 0, sh - 1);
}

static void flush_absolute(struct absolute_state *axis, uint64_t now_ns) {
    if (!axis->dirty) return;
    ensure_focus_fresh(now_ns);
    int sx = 0, sy = 0;
    map_absolute_to_surface(axis, &sx, &sy);
    xcb_test_fake_input(conn, XCB_MOTION_NOTIFY, 0, XCB_CURRENT_TIME, XCB_NONE,
                        (int16_t)sx, (int16_t)sy, 0);
    cursor_surf_x = sx;
    cursor_surf_y = sy;
    cursor_pos_valid = 1;
    axis->dirty = 0;
    record_mouse_activity(now_ns);
}

static unsigned int map_button_code(unsigned char kind, uint16_t code) {
    if (kind == ROUTE_PEN_TABLET) {
        if (code == BTN_TOUCH || code == BTN_LEFT) return 1;
        if (code == BTN_STYLUS2 || code == BTN_MIDDLE) return 2;
        if (code == BTN_STYLUS || code == BTN_RIGHT) return 3;
        return 0;
    }
    return code == BTN_LEFT ? 1 : code == BTN_MIDDLE ? 2 :
           code == BTN_RIGHT ? 3 : code == BTN_SIDE ? 8 :
           code == BTN_EXTRA ? 9 : 0;
}

static void event(unsigned char kind, int fd, const struct input_event *e, uint64_t now_ns) {
    struct absolute_state *axis = &absolute[fd];
    if (e->type == EV_KEY) {
        if (kind == ROUTE_KBD) {
            if (e->code <= 247 && e->value != 2)
                xcb_test_fake_input(conn, e->value ? XCB_KEY_PRESS : XCB_KEY_RELEASE,
                                    (uint8_t)(e->code + 8), XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0);
        } else if (kind == ROUTE_TOUCHSCREEN) {
            if (e->code == BTN_TOUCH) {
                if (e->value != 0) {
                    if (!axis->touch_down) {
                        axis->pending_down = 1;
                        axis->pending_up = 0;
                    }
                } else {
                    if (axis->touch_down) {
                        axis->pending_up = 1;
                        axis->pending_down = 0;
                    } else {
                        axis->pending_down = 0;
                    }
                }
            }
        } else {
            unsigned int n = map_button_code(kind, e->code);
            if (n) {
                if ((kind == ROUTE_ABS_MOUSE || kind == ROUTE_PEN_TABLET) && axis->dirty)
                    flush_absolute(axis, now_ns);
                button(n, e->value != 0);
                record_mouse_activity(now_ns);
            }
        }
    } else if (e->type == EV_REL) {
        if (e->code == REL_X || e->code == REL_Y) {
            ensure_focus_fresh(now_ns);
            if (!cursor_pos_valid || (now_ns - last_ptr_sync_ns > 80000000ULL))
                sync_pointer_to_surface(now_ns);
            int dx = e->code == REL_X ? e->value : 0;
            int dy = e->code == REL_Y ? e->value : 0;
            xcb_test_fake_input(conn, XCB_MOTION_NOTIFY, 1, XCB_CURRENT_TIME, XCB_NONE,
                                (int16_t)dx, (int16_t)dy, 0);
            int max_sx = win_w > 0 ? win_w - 1 : 0;
            int max_sy = win_h > 0 ? win_h - 1 : 0;
            cursor_surf_x = clamp_int(cursor_surf_x + dx, 0, max_sx);
            cursor_surf_y = clamp_int(cursor_surf_y + dy, 0, max_sy);
            cursor_pos_valid = 1;
            record_mouse_activity(now_ns);
        } else if (e->code == REL_WHEEL || e->code == REL_HWHEEL) {
            unsigned int n = e->code == REL_WHEEL ? (e->value > 0 ? 4 : 5) : (e->value > 0 ? 7 : 6);
            for (int i = 0; i < abs(e->value) && i < 32; ++i) { button(n, 1); button(n, 0); }
            record_mouse_activity(now_ns);
        }
        /* High-resolution wheel events accompany legacy events; avoid doubling. */
    } else if (e->type == EV_ABS) {
        if (kind == ROUTE_ABS_MOUSE || kind == ROUTE_PEN_TABLET) {
            if (e->code == ABS_X) { axis->x = e->value; axis->dirty = 1; }
            else if (e->code == ABS_Y) { axis->y = e->value; axis->dirty = 1; }
        } else if (kind == ROUTE_TOUCHSCREEN) {
            if (e->code == ABS_MT_SLOT) {
                axis->slot = e->value;
            } else if (e->code == ABS_MT_TRACKING_ID) {
                if (e->value >= 0) {
                    if (!axis->touch_down && !axis->pending_down) {
                        axis->primary_slot = axis->slot;
                        axis->pending_down = 1;
                        axis->pending_up = 0;
                    }
                } else if (axis->primary_slot == axis->slot || (axis->primary_slot < 0 && axis->slot == 0)) {
                    if (axis->touch_down) {
                        axis->pending_up = 1;
                        axis->pending_down = 0;
                    } else {
                        axis->pending_down = 0;
                    }
                    axis->primary_slot = -1;
                }
            } else if ((e->code == ABS_MT_POSITION_X && (axis->primary_slot < 0 || axis->slot == axis->primary_slot)) || e->code == ABS_X) {
                axis->x = e->value;
                axis->dirty = 1;
            } else if ((e->code == ABS_MT_POSITION_Y && (axis->primary_slot < 0 || axis->slot == axis->primary_slot)) || e->code == ABS_Y) {
                axis->y = e->value;
                axis->dirty = 1;
            }
        }
    } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
        if ((kind == ROUTE_ABS_MOUSE || kind == ROUTE_PEN_TABLET || kind == ROUTE_TOUCHSCREEN) && axis->dirty)
            flush_absolute(axis, now_ns);
        if (kind == ROUTE_TOUCHSCREEN) {
            if (axis->pending_down) {
                button(1, 1);
                axis->touch_down = 1;
                axis->pending_down = 0;
                record_mouse_activity(now_ns);
            }
            if (axis->pending_up) {
                button(1, 0);
                axis->touch_down = 0;
                axis->pending_up = 0;
                record_mouse_activity(now_ns);
            }
        }
        xcb_flush(conn);
    }
}

static uint32_t blend_argb_over(uint32_t src, uint32_t bg_px) {
    uint32_t a = src >> 24;
    if (a == 0) return bg_px;
    if (a == 255) return src;
    uint32_t inv = 255u - a;
    uint32_t sr = (src >> 16) & 0xffu;
    uint32_t sg = (src >> 8) & 0xffu;
    uint32_t sb = src & 0xffu;
    uint32_t br = (bg_px >> 16) & 0xffu;
    uint32_t bg_g = (bg_px >> 8) & 0xffu;
    uint32_t bb = bg_px & 0xffu;
    uint32_t or_c = sr + (br * inv + 127u) / 255u;
    uint32_t og_c = sg + (bg_g * inv + 127u) / 255u;
    uint32_t ob_c = sb + (bb * inv + 127u) / 255u;
    if (or_c > 255u) or_c = 255u;
    if (og_c > 255u) og_c = 255u;
    if (ob_c > 255u) ob_c = 255u;
    return 0xff000000u | (or_c << 16) | (og_c << 8) | ob_c;
}

int gamescope_cursor_overlay(int frame_w, int frame_h, const uint32_t *bg,
                             int *out_x, int *out_y, int *out_w, int *out_h,
                             uint32_t *patch, int max_dim) {
    if (!enabled || desktop_mode() || !bg || !out_x || !out_y || !out_w || !out_h || !patch ||
        frame_w <= 0 || frame_h <= 0 || max_dim <= 0)
        return 0;

    uint64_t now_ns = monotonic_ns();
    uint64_t last_ns = atomic_load_explicit(&last_mouse_ns, memory_order_relaxed);
    if (!last_ns || now_ns - last_ns > 5000000000ULL)
        return 0;

    if (pthread_mutex_trylock(&mutex) != 0)
        return 0;

    int ret = 0;
    if (!conn || xcb_connection_has_error(conn) != 0) goto out;

    drain_xcb_events();
    if (cursor_dirty) refresh_cursor_image();
    if (focus_dirty) refresh_focus_geometry(now_ns);

    if (!conn || xcb_connection_has_error(conn) != 0 ||
        !cur_has_alpha || cur_w <= 0 || cur_h <= 0 || win_w <= 0 || win_h <= 0 || !cursor_pos_valid)
        goto out;

    double sx_ratio = (double)frame_w / (double)win_w;
    double sy_ratio = (double)frame_h / (double)win_h;
    double scale = sx_ratio < sy_ratio ? sx_ratio : sy_ratio;
    if (scale <= 0.0) scale = 1.0;

    double off_x = ((double)frame_w - (double)win_w * scale) * 0.5;
    double off_y = ((double)frame_h - (double)win_h * scale) * 0.5;

    int draw_x = round_int((double)cursor_surf_x * scale + off_x) - cur_xhot;
    int draw_y = round_int((double)cursor_surf_y * scale + off_y) - cur_yhot;

    int x0 = draw_x < 0 ? 0 : draw_x;
    int y0 = draw_y < 0 ? 0 : draw_y;
    int x1 = draw_x + cur_w;
    int y1 = draw_y + cur_h;
    if (x1 > frame_w) x1 = frame_w;
    if (y1 > frame_h) y1 = frame_h;

    int clip_w = x1 - x0;
    int clip_h = y1 - y0;
    if (clip_w > max_dim) clip_w = max_dim;
    if (clip_h > max_dim) clip_h = max_dim;
    if (clip_w <= 0 || clip_h <= 0) goto out;

    for (int py = 0; py < clip_h; ++py) {
        int sy = (y0 + py) - draw_y;
        int fx_row = (y0 + py) * frame_w;
        for (int px = 0; px < clip_w; ++px) {
            int sx = (x0 + px) - draw_x;
            uint32_t src = cur_pixels[sy * cur_w + sx];
            uint32_t bg_px = bg[fx_row + (x0 + px)];
            patch[py * clip_w + px] = blend_argb_over(src, bg_px);
        }
    }

    *out_x = x0;
    *out_y = y0;
    *out_w = clip_w;
    *out_h = clip_h;
    ret = 1;

out:
    pthread_mutex_unlock(&mutex);
    return ret;
}

int gamescope_cursor_snapshot(int frame_w, int frame_h,
                              int *out_x, int *out_y, int *out_w, int *out_h,
                              uint32_t *out_pixels, int max_dim) {
    if (!enabled || desktop_mode() || !out_x || !out_y || !out_w || !out_h || !out_pixels ||
        frame_w <= 0 || frame_h <= 0 || max_dim <= 0)
        return 0;

    uint64_t now_ns = monotonic_ns();
    uint64_t last_ns = atomic_load_explicit(&last_mouse_ns, memory_order_relaxed);
    if (!last_ns || now_ns - last_ns > 5000000000ULL)
        return 0;

    if (pthread_mutex_trylock(&mutex) != 0)
        return 0;

    int ret = 0;
    if (!conn || xcb_connection_has_error(conn) != 0) goto out;

    drain_xcb_events();
    if (cursor_dirty) refresh_cursor_image();
    if (focus_dirty) refresh_focus_geometry(now_ns);

    if (!conn || xcb_connection_has_error(conn) != 0 ||
        !cur_has_alpha || cur_w <= 0 || cur_h <= 0 || win_w <= 0 || win_h <= 0 || !cursor_pos_valid)
        goto out;

    double sx_ratio = (double)frame_w / (double)win_w;
    double sy_ratio = (double)frame_h / (double)win_h;
    double scale = sx_ratio < sy_ratio ? sx_ratio : sy_ratio;
    if (scale <= 0.0) scale = 1.0;

    double off_x = ((double)frame_w - (double)win_w * scale) * 0.5;
    double off_y = ((double)frame_h - (double)win_h * scale) * 0.5;

    int draw_x = round_int((double)cursor_surf_x * scale + off_x) - cur_xhot;
    int draw_y = round_int((double)cursor_surf_y * scale + off_y) - cur_yhot;

    int x0 = draw_x < 0 ? 0 : draw_x;
    int y0 = draw_y < 0 ? 0 : draw_y;
    int x1 = draw_x + cur_w;
    int y1 = draw_y + cur_h;
    if (x1 > frame_w) x1 = frame_w;
    if (y1 > frame_h) y1 = frame_h;

    int clip_w = x1 - x0;
    int clip_h = y1 - y0;
    if (clip_w > max_dim) clip_w = max_dim;
    if (clip_h > max_dim) clip_h = max_dim;
    if (clip_w <= 0 || clip_h <= 0) goto out;

    for (int py = 0; py < clip_h; ++py) {
        int sy = (y0 + py) - draw_y;
        for (int px = 0; px < clip_w; ++px) {
            int sx = (x0 + px) - draw_x;
            out_pixels[py * clip_w + px] = cur_pixels[sy * cur_w + sx];
        }
    }

    *out_x = x0;
    *out_y = y0;
    *out_w = clip_w;
    *out_h = clip_h;
    ret = 1;

out:
    pthread_mutex_unlock(&mutex);
    return ret;
}

ssize_t write(int fd, const void *buf, size_t count) {
    unsigned char kind = fd >= 0 && fd < MAXFD ? atomic_load(&routes[fd]) : ROUTE_NONE;
    if (enabled && screenshot_chord_enabled &&
        (kind == ROUTE_NONE || kind == ROUTE_UHID_XBOX) &&
        buf && count == sizeof(struct uhid_event)) {
        const struct uhid_event *uev = buf;
        if (uev->type == UHID_CREATE2 && (uev->u.create2.vendor & 0xffffu) == 0x045eu) {
            pthread_mutex_lock(&mutex);
            alloc_xbox_slot_locked(fd);
            ensure_chord_thread_locked();
            atomic_store(&routes[fd], ROUTE_UHID_XBOX);
            fprintf(stderr,
                    "[gamescope-input] Gamepad screenshot/Guide helper active on %.64s (vendor=0x%08x product=0x%08x)\n",
                    (const char *)uev->u.create2.name,
                    (unsigned)uev->u.create2.vendor,
                    (unsigned)uev->u.create2.product);
            pthread_mutex_unlock(&mutex);
            return syscall(SYS_write, fd, buf, count);
        }
    }
    if (kind == ROUTE_UHID_XBOX) {
        const struct uhid_event *in_ev = buf;
        if (in_ev && count == sizeof(struct uhid_event) && in_ev->type == UHID_DESTROY) {
            atomic_store(&routes[fd], ROUTE_NONE);
            pthread_mutex_lock(&mutex);
            struct xbox_chord_state *s = find_xbox_slot_locked(fd);
            if (s) {
                reset_xbox_slot_locked(s, 1);
                if (chord_cond_init) pthread_cond_signal(&chord_cond);
            }
            pthread_mutex_unlock(&mutex);
            return syscall(SYS_write, fd, buf, count);
        }
        if (!screenshot_chord_enabled || desktop_mode() || !in_ev || count != sizeof(struct uhid_event)) {
            if (desktop_mode()) {
                pthread_mutex_lock(&mutex);
                struct xbox_chord_state *s = find_xbox_slot_locked(fd);
                if (s) reset_xbox_slot_locked(s, 0);
                pthread_mutex_unlock(&mutex);
            }
            return syscall(SYS_write, fd, buf, count);
        }
        if (in_ev->type != UHID_INPUT2 || in_ev->u.input2.size < 16 ||
            in_ev->u.input2.size > 17 || in_ev->u.input2.data[0] != XBOX_REP_ID) {
            return syscall(SYS_write, fd, buf, count);
        }
        struct uhid_event out_ev = *in_ev;
        pthread_mutex_lock(&mutex);
        struct xbox_chord_state *s = find_xbox_slot_locked(fd);
        if (s) process_xbox_input(s, &out_ev, monotonic_ns());
        ssize_t wr = syscall(SYS_write, fd, &out_ev, count);
        pthread_mutex_unlock(&mutex);
        return wr;
    }
    if (kind == ROUTE_EVDEV_XBOX) {
        if (!screenshot_chord_enabled || desktop_mode() || !buf || (count % sizeof(struct input_event)) != 0) {
            if (desktop_mode()) {
                pthread_mutex_lock(&mutex);
                struct xbox_chord_state *s = find_xbox_slot_locked(fd);
                if (s) reset_xbox_slot_locked(s, 0);
                pthread_mutex_unlock(&mutex);
            }
            return syscall(SYS_write, fd, buf, count);
        }
        const struct input_event *events = buf;
        size_t nevents = count / sizeof(*events);
        pthread_mutex_lock(&mutex);
        struct xbox_chord_state *s = find_xbox_slot_locked(fd);
        if (!s) {
            pthread_mutex_unlock(&mutex);
            return syscall(SYS_write, fd, buf, count);
        }
        uint64_t now_ns = monotonic_ns();
        for (size_t i = 0; i < nevents; ++i) {
            process_evdev_xbox_event(s, &events[i], now_ns);
        }
        pthread_mutex_unlock(&mutex);
        return (ssize_t)count;
    }
    if (!kind || desktop_mode()) return syscall(SYS_write, fd, buf, count);
    if (count % sizeof(struct input_event)) { errno = EINVAL; return -1; }

    pthread_mutex_lock(&mutex);
    if (!open_xcb()) {
        pthread_mutex_unlock(&mutex);
        return (ssize_t)count;
    }

    drain_xcb_events();
    uint64_t now_ns = monotonic_ns();
    struct absolute_state saved_axis = absolute[fd];
    const struct input_event *events = buf;
    size_t nevents = count / sizeof(*events);
    for (size_t i = 0; i < nevents; ++i)
        event(kind, fd, &events[i], now_ns);

    if (xcb_flush(conn) <= 0 || xcb_connection_has_error(conn) != 0) {
        drop_xcb();
        if (open_xcb()) {
            absolute[fd] = saved_axis;
            now_ns = monotonic_ns();
            for (size_t i = 0; i < nevents; ++i)
                event(kind, fd, &events[i], now_ns);
            xcb_flush(conn);
        }
    }

    pthread_mutex_unlock(&mutex);
    return (ssize_t)count;
}

int close(int fd) {
    if (fd >= 0 && fd < MAXFD) {
        unsigned char prev = atomic_exchange(&routes[fd], ROUTE_NONE);
        if (prev == ROUTE_UHID_XBOX || prev == ROUTE_EVDEV_XBOX) {
            pthread_mutex_lock(&mutex);
            struct xbox_chord_state *s = find_xbox_slot_locked(fd);
            if (s) {
                reset_xbox_slot_locked(s, 1);
                if (chord_cond_init) pthread_cond_signal(&chord_cond);
            }
            pthread_mutex_unlock(&mutex);
        }
    }
    return syscall(SYS_close, fd);
}
