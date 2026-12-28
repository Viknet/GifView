#include "presenter.h"
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#include "shell.h"

static size_t buffer_size(const buffer *b) { return (size_t)b->width * b->height * 4; }

buffer *buffer_new(int width, int height) {
    buffer *b = checked_alloc(sizeof *b);
    b->width = width;
    b->height = height;
    b->fd = memfd_create("gifview", MFD_CLOEXEC);
    if (b->fd >= 0 && !ftruncate(b->fd, buffer_size(b))) {
        b->data = mmap(NULL, buffer_size(b), PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0);
        if (b->data != MAP_FAILED) return b;
    }
    if (b->fd >= 0) close(b->fd);
    free(b);
    return NULL;
}

static void buffer_free(buffer *b) {
    if (b->wl) wl_buffer_destroy(b->wl);
    if (b->fd >= 0) close(b->fd);
    munmap(b->data, buffer_size(b));
    free(b);
}

static void on_release(void *data, struct wl_buffer *wl) {
    (void)wl;
    buffer *b = data;
    b->busy = false;
    if (b->dropped) buffer_free(b);
}
static const struct wl_buffer_listener buffer_listener = {on_release};

void buffer_attach(buffer *b, struct wl_surface *surface) {
    if (!b->wl) {
        // wl_shm sizes are 32-bit. The largest canvas is exactly 1 GiB.
        struct wl_shm_pool *pool = wl_shm_create_pool(way.shm, b->fd, buffer_size(b));
        b->wl = wl_shm_pool_create_buffer(pool, 0, b->width, b->height, b->width * 4, WL_SHM_FORMAT_ARGB8888);
        wl_shm_pool_destroy(pool);
        wl_buffer_add_listener(b->wl, &buffer_listener, b);
        close(b->fd);
        b->fd = -1;
    }
    b->busy = true;
    wl_surface_attach(surface, b->wl, 0, 0);
    wl_surface_damage_buffer(surface, 0, 0, b->width, b->height);
}

void buffer_drop(buffer *b) {
    if (b->busy)
        b->dropped = true;
    else
        buffer_free(b);
}

void presenter_init(presenter *p, int width, int height) {
    *p = (presenter){.width = width, .height = height, .shown = -1, .ready = -1};
}

void presenter_choose(presenter *p) {
    if (p->ready >= 0) {  // Never shown, so it can be overwritten.
        p->target = p->ready;
        return;
    }
    int fallback = p->shown < 0 ? 0 : p->shown;
    for (int i = 0; i < 3; i++) {
        if (i == p->shown) continue;
        fallback = i;
        if (!p->pool[i] || !p->pool[i]->busy) break;
    }
    p->target = fallback;
}

bool presenter_prepare(presenter *p, gv_gif *gif) {
    buffer **b = &p->pool[p->target];
    if (!*b) *b = buffer_new(p->width, p->height);
    if (!*b) return false;
    gv_compose(gif, (*b)->data, (size_t)p->width * 4);
    p->ready = p->target;
    return true;
}

void presenter_show(presenter *p, struct wl_surface *surface) {
    if (p->ready < 0) return;
    buffer_attach(p->pool[p->ready], surface);
    p->shown = p->ready;
    p->ready = -1;
}

void presenter_free(presenter *p) {
    for (int i = 0; i < 3; i++)
        if (p->pool[i]) buffer_drop(p->pool[i]);
}
