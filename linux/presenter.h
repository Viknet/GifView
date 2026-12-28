// Shared memory buffers, and the pool of them that holds composed frames.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>
#include "gifview.h"

typedef struct buffer {
    void *data;  // Premultiplied BGRA.
    int width, height;
    int fd;
    struct wl_buffer *wl;  // Created when first attached.
    bool busy;             // The compositor may be reading it.
    bool dropped;
} buffer;

// Needs no Wayland connection. Returns NULL if there is not enough memory.
buffer *buffer_new(int width, int height);
void buffer_attach(buffer *b, struct wl_surface *surface);
// Frees the buffer once the compositor is done with it.
void buffer_drop(buffer *b);

typedef struct {
    int width, height;
    buffer *pool[3];  // Created on demand: a still image needs only one.
    int shown, ready;  // Index into `pool`, or -1.
    int target;
} presenter;

void presenter_init(presenter *p, int width, int height);
// Main thread: chooses the buffer for the next `prepare`.
void presenter_choose(presenter *p);
// Decoder thread: consumes the ready frame of `gif`. False: out of memory.
bool presenter_prepare(presenter *p, gv_gif *gif);
// Main thread, after `prepare` ended: attaches the frame without a commit.
void presenter_show(presenter *p, struct wl_surface *surface);
void presenter_free(presenter *p);
