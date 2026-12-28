// Wayland connection, main loop, timers and tracing.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>
#include "cursor-shape-v1.h"
#include "fractional-scale-v1.h"
#include "presentation-time.h"
#include "viewporter.h"
#include "xdg-activation-v1.h"
#include "xdg-decoration-unstable-v1.h"
#include "xdg-shell.h"

#define MS 1000000ull  // In nanoseconds, like all times here.

// Globals of the compositor. Those in the second group can be NULL.
struct wayland {
    struct wl_display *display;
    struct wl_compositor *compositor;
    struct wl_subcompositor *subcompositor;
    struct wl_shm *shm;
    struct xdg_wm_base *wm_base;
    struct wp_viewporter *viewporter;

    struct wl_seat *seat;
    struct wp_fractional_scale_manager_v1 *scales;
    struct zxdg_decoration_manager_v1 *decorations;
    struct wp_cursor_shape_manager_v1 *cursor_shapes;
    struct xdg_activation_v1 *activation;
    struct wp_presentation *presentation;  // Only while tracing.
};
extern struct wayland way;

uint64_t now_ns(void);

// Fires once in the main loop. Zero-initialize, then set `fire`.
typedef struct timer {
    void (*fire)(void *data);
    void *data;
    uint64_t due;
    bool active;
    struct timer *next;
} timer;
void timer_set(timer *t, uint64_t delay);
void timer_stop(timer *t);

// Makes the main loop call `viewer_wake`. For use from other threads.
void wake_main(void);
void quit(int code);

// Starts another process showing `path`. `token` can be NULL.
void spawn_viewer(const char *path, const char *token);

// GIFVIEW_TRACE=1 prints events with the time since launch.
extern bool tracing;
__attribute__((format(printf, 1, 2))) void trace(const char *format, ...);

void *checked_alloc(size_t size);  // Zeroed; ends the process on failure.
char *checked_copy(const char *text);
