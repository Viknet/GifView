// Linux application: launching, the Wayland connection and the main loop.
#include "shell.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>
#include "desktop.h"
#include "movie.h"
#include "viewer.h"

extern char **environ;

struct wayland way;
static int wake_fd = -1;
static int exit_code = -1;

void *checked_alloc(size_t size) {
    void *p = calloc(1, size);
    if (!p) abort();
    return p;
}

char *checked_copy(const char *text) {
    char *copy = strdup(text);
    if (!copy) abort();
    return copy;
}

uint64_t now_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000ull + t.tv_nsec;
}

// --- Tracing ---

bool tracing;
static uint64_t trace_start;

static void start_tracing(void) {
    tracing = getenv("GIFVIEW_TRACE") != NULL;
    // The process start time in /proc is too coarse, so benchmarks pass the
    // time at which they start the process.
    const char *start = getenv("GIFVIEW_START_NS");
    trace_start = start ? strtoull(start, NULL, 10) : now_ns();
}

void trace(const char *format, ...) {
    if (!tracing) return;
    char text[512];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    fprintf(stderr, "%8.2f %s\n", (now_ns() - trace_start) / 1e6, text);
}

// --- Timers ---

static timer *timers;

void timer_stop(timer *t) {
    if (!t->active) return;
    timer **link = &timers;
    while (*link != t) link = &(*link)->next;
    *link = t->next;
    t->active = false;
}

void timer_set(timer *t, uint64_t delay) {
    timer_stop(t);
    t->due = now_ns() + delay;
    t->active = true;
    t->next = timers;
    timers = t;
}

static timer *next_timer(void) {
    timer *next = timers;
    for (timer *t = timers; t; t = t->next)
        if (t->due < next->due) next = t;
    return next;
}

static void fire_timers(void) {
    // Bounded by the time now, or a timer that sets itself could spin.
    uint64_t now = now_ns();
    for (timer *t; (t = next_timer()) && t->due <= now;) {
        timer_stop(t);
        t->fire(t->data);
    }
}

// --- Main loop ---

void wake_main(void) {
    uint64_t one = 1;
    // Fails only if the counter is full, and then the loop wakes anyway.
    if (write(wake_fd, &one, sizeof one) < 0) return;
}

void quit(int code) { exit_code = code; }

static void connection_lost(void) {
    int error = wl_display_get_error(way.display);
    if (error == EPROTO) {
        const struct wl_interface *interface = NULL;
        uint32_t id, code = wl_display_get_protocol_error(way.display, &interface, &id);
        fprintf(stderr, "gifview: Wayland protocol error %u on %s\n", code, interface ? interface->name : "?");
    } else {
        fprintf(stderr, "gifview: Wayland connection lost: %s\n", strerror(error ? error : errno));
    }
    exit(1);
}

static void run_loop(void) {
    while (exit_code < 0) {
        struct pollfd fds[3] = {{.fd = -1, .events = POLLIN},
                                {.fd = wake_fd, .events = POLLIN},
                                {.fd = desktop_fd(), .events = POLLIN}};
        if (way.display) {
            while (wl_display_prepare_read(way.display))
                if (wl_display_dispatch_pending(way.display) < 0) connection_lost();
            // Dispatching may have ended the loop or set timers.
            if (exit_code >= 0) {
                wl_display_cancel_read(way.display);
                break;
            }
            fds[0].fd = wl_display_get_fd(way.display);
            if (wl_display_flush(way.display) < 0) {
                if (errno == EAGAIN) fds[0].events |= POLLOUT;
                // Otherwise reading below reports the error.
            }
        }
        struct timespec wait, *timeout = NULL;
        timer *next = next_timer();
        if (next) {
            uint64_t now = now_ns(), left = next->due > now ? next->due - now : 0;
            wait = (struct timespec){left / 1000000000, left % 1000000000};
            timeout = &wait;
        }
        int ready = ppoll(fds, 3, timeout, NULL);
        if (way.display) {
            if (ready > 0 && fds[0].revents & ~POLLOUT) {
                if (wl_display_read_events(way.display) < 0) connection_lost();
            } else {
                wl_display_cancel_read(way.display);
            }
            if (wl_display_dispatch_pending(way.display) < 0) connection_lost();
        }
        if (ready > 0 && fds[1].revents) {
            uint64_t count;
            if (read(wake_fd, &count, sizeof count) > 0) viewer_wake();
        }
        if (ready > 0 && fds[2].revents) desktop_dispatch();
        fire_timers();
    }
}

// --- Globals ---

static void on_ping(void *data, struct xdg_wm_base *base, uint32_t serial) {
    (void)data;
    xdg_wm_base_pong(base, serial);
}
static const struct xdg_wm_base_listener base_listener = {on_ping};

static void on_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version) {
    (void)data;
    struct {
        void *slot;
        const struct wl_interface *interface;
        uint32_t version;
    } wanted[] = {
        {&way.compositor, &wl_compositor_interface, 4},
        {&way.subcompositor, &wl_subcompositor_interface, 1},
        {&way.shm, &wl_shm_interface, 1},
        {&way.wm_base, &xdg_wm_base_interface, 6},
        {&way.viewporter, &wp_viewporter_interface, 1},
        {&way.seat, &wl_seat_interface, 5},
        {&way.scales, &wp_fractional_scale_manager_v1_interface, 1},
        {&way.decorations, &zxdg_decoration_manager_v1_interface, 1},
        {&way.cursor_shapes, &wp_cursor_shape_manager_v1_interface, 1},
        {&way.activation, &xdg_activation_v1_interface, 1},
        {tracing ? &way.presentation : NULL, &wp_presentation_interface, 1},
    };
    for (size_t i = 0; i < sizeof wanted / sizeof *wanted; i++) {
        void **slot = wanted[i].slot;
        if (!slot || *slot || strcmp(interface, wanted[i].interface->name)) continue;
        uint32_t use = version < wanted[i].version ? version : wanted[i].version;
        *slot = wl_registry_bind(registry, name, wanted[i].interface, use);
    }
}
static void on_global_remove(void *data, struct wl_registry *registry, uint32_t name) {
    (void)data, (void)registry, (void)name;
}
static const struct wl_registry_listener registry_listener = {on_global, on_global_remove};

static void connect_wayland(void) {
    way.display = wl_display_connect(NULL);
    if (!way.display) {
        fprintf(stderr, "gifview: cannot connect to a Wayland compositor\n");
        exit(1);
    }
    struct wl_registry *registry = wl_display_get_registry(way.display);
    wl_registry_add_listener(registry, &registry_listener, NULL);
    if (wl_display_roundtrip(way.display) < 0) connection_lost();
    if (!way.compositor || !way.subcompositor || !way.shm || !way.wm_base || !way.viewporter) {
        fprintf(stderr, "gifview: the compositor lacks xdg-shell, viewporter or subsurfaces\n");
        exit(1);
    }
    xdg_wm_base_add_listener(way.wm_base, &base_listener, NULL);
    trace("connected");
}

// --- Launching ---

void spawn_viewer(const char *path, const char *token) {
    if (token)
        setenv("XDG_ACTIVATION_TOKEN", token, 1);
    char *args[] = {"gifview", (char *)path, NULL};
    pid_t pid;
    int error = posix_spawn(&pid, "/proc/self/exe", NULL, NULL, args, environ);
    if (error) fprintf(stderr, "gifview: cannot open another window: %s\n", strerror(error));
    unsetenv("XDG_ACTIVATION_TOKEN");
}

static void files_chosen(char **paths, int count) {
    for (int i = 0; i < count; i++) spawn_viewer(paths[i], NULL);
    quit(count < 0);
}

int gv_shell_main(const char *path) {
    start_tracing();
    trace("main");
    // Other viewers that were started from here are never waited for.
    sigaction(SIGCHLD, &(struct sigaction){.sa_handler = SIG_DFL, .sa_flags = SA_NOCLDWAIT}, NULL);
    wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);

    if (path) {
        movie *first = movie_new(path);
        desktop_load_state();
        connect_wayland();
        viewer_open(first, path);
    } else {
        desktop_load_state();
        desktop_connect();
        desktop_choose_files(files_chosen);
    }
    run_loop();
    if (way.display) wl_display_flush(way.display);
    // Everything else ends with the process.
    fflush(NULL);
    _exit(exit_code);
}

// cursor-shape-v1 refers to this for a request that is not used here. The real
// definition would need the whole tablet protocol.
const struct wl_interface zwp_tablet_tool_v2_interface = {"zwp_tablet_tool_v2", 1, 0, NULL, 0, NULL};
