#include "movie.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include "gifview.h"
#include "presenter.h"
#include "shell.h"

// How long a slideshow stays on a file at least.
#define MINIMUM_TIME (5000 * MS)

struct movie {
    char *path;
    pthread_t thread;
    pthread_mutex_t mutex;
    pthread_cond_t changed;
    bool job, done, stop;  // Guarded by `mutex`.

    // Used by the thread between `job` and `done`, else by the main thread.
    gv_gif *gif;
    presenter presenter;
    char error[256];
    uint32_t width, height;
    uint32_t delay;  // Of the prepared frame, in ms.
    int result;      // Of gv_advance.

    struct wl_surface *surface;
    bool (*finished)(void);
    timer timer;
    bool looped;  // The prepared frame starts another pass.
    uint64_t due;  // When to show the prepared frame.
    uint64_t last_shown;
    uint64_t played;  // Total length of the frames so far, without pauses.
    bool waiting;     // A frame came due while hidden or paused.
    bool still;       // Nothing more to decode.
    bool hidden, paused, slideshow;

    // Compositors do not send this callback while the window is invisible.
    struct wl_callback *callback;
    uint64_t callback_since;
    bool starved;
};

static void frame_due(movie *m);

// --- Decoder thread ---

static void open_file(movie *m) {
    m->gif = gv_open(m->path, m->error, sizeof m->error);
    if (!m->gif) return;
    gv_size(m->gif, &m->width, &m->height);
    presenter_init(&m->presenter, m->width, m->height);
    if (gv_advance(m->gif, &m->delay) != GV_FRAME)
        snprintf(m->error, sizeof m->error, "The file has no readable images.");
    else if (!presenter_prepare(&m->presenter, m->gif))
        snprintf(m->error, sizeof m->error, "Not enough memory.");
    trace("first frame decoded");
}

static void decode_next(movie *m) {
    m->result = gv_advance(m->gif, &m->delay);
    if (m->result != GV_FRAME && m->result != GV_LOOPED) {
        gv_close(m->gif);
        m->gif = NULL;
    } else if (!presenter_prepare(&m->presenter, m->gif)) {
        m->result = GV_ERROR;
    }
}

static void *decoder(void *data) {
    movie *m = data;
    open_file(m);
    pthread_mutex_lock(&m->mutex);
    m->done = true;
    pthread_cond_signal(&m->changed);
    while (true) {
        while (!m->job && !m->stop) pthread_cond_wait(&m->changed, &m->mutex);
        if (m->stop) break;
        m->job = false;
        pthread_mutex_unlock(&m->mutex);
        decode_next(m);
        pthread_mutex_lock(&m->mutex);
        m->done = true;
        wake_main();
    }
    pthread_mutex_unlock(&m->mutex);
    return NULL;
}

// --- Life cycle ---

static void timer_fired(void *data);

movie *movie_new(const char *path) {
    movie *m = checked_alloc(sizeof *m);
    m->path = checked_copy(path);
    m->timer.fire = timer_fired;
    m->timer.data = m;
    pthread_mutex_init(&m->mutex, NULL);
    pthread_cond_init(&m->changed, NULL);
    if (pthread_create(&m->thread, NULL, decoder, m)) {
        perror("gifview: thread");
        exit(1);
    }
    return m;
}

const char *movie_wait(movie *m) {
    pthread_mutex_lock(&m->mutex);
    while (!m->done) pthread_cond_wait(&m->changed, &m->mutex);
    pthread_mutex_unlock(&m->mutex);
    return m->error[0] ? m->error : NULL;
}

void movie_size(const movie *m, int *width, int *height) {
    *width = m->width;
    *height = m->height;
}

void movie_free(movie *m) {
    timer_stop(&m->timer);
    pthread_mutex_lock(&m->mutex);
    m->stop = true;
    pthread_cond_signal(&m->changed);
    pthread_mutex_unlock(&m->mutex);
    pthread_join(m->thread, NULL);
    if (m->callback) wl_callback_destroy(m->callback);
    presenter_free(&m->presenter);
    gv_close(m->gif);
    pthread_cond_destroy(&m->changed);
    pthread_mutex_destroy(&m->mutex);
    free(m->path);
    free(m);
}

// --- Animation ---

static bool resting(const movie *m) { return m->hidden || m->starved || m->paused; }

static void schedule_still(movie *m) {
    if (m->still && m->slideshow && !resting(m)) timer_set(&m->timer, MINIMUM_TIME);
}

static void resume(movie *m) {
    schedule_still(m);
    if (m->waiting && !resting(m)) {
        m->waiting = false;
        m->due = now_ns();
        frame_due(m);
    }
}

static void on_frame(void *data, struct wl_callback *callback, uint32_t time) {
    (void)time;
    movie *m = data;
    wl_callback_destroy(callback);
    m->callback = NULL;
    if (!m->starved) return;
    m->starved = false;
    trace("visible again");
    resume(m);
}
static const struct wl_callback_listener frame_listener = {on_frame};

static void check_starved(movie *m) {
    if (m->starved || !m->callback || now_ns() - m->callback_since < 1000 * MS) return;
    m->starved = true;
    trace("not visible");
}

// Shows the prepared frame and prepares the next one.
static void show_frame(movie *m) {
    uint64_t now = now_ns(), length = m->delay * MS;
    if (now > m->due + 1000 * MS) m->due = now;  // Do not chase long stalls.
    // Skip a frame whose time has already passed, but keep some motion.
    if (now < m->due + length || now > m->last_shown + 100 * MS) {
        presenter_show(&m->presenter, m->surface);
        if (!m->callback) {
            m->callback = wl_surface_frame(m->surface);
            m->callback_since = now;
            wl_callback_add_listener(m->callback, &frame_listener, m);
        }
        wl_surface_commit(m->surface);
        m->last_shown = now;
        trace("frame");
    }
    m->due += length;
    m->played += length;
    presenter_choose(&m->presenter);
    pthread_mutex_lock(&m->mutex);
    m->job = true;
    m->done = false;
    pthread_cond_signal(&m->changed);
    pthread_mutex_unlock(&m->mutex);
}

// The prepared frame's time has come.
static void frame_due(movie *m) {
    check_starved(m);
    if (resting(m)) {
        m->waiting = true;
        return;
    }
    if (m->looped) {
        m->looped = false;
        if (m->played >= MINIMUM_TIME && m->finished()) return;
    }
    show_frame(m);
}

static void timer_fired(void *data) {
    movie *m = data;
    if (!m->still) {
        frame_due(m);
        return;
    }
    check_starved(m);
    if (resting(m) || !m->slideshow) return;
    if (m->finished()) return;
    schedule_still(m);  // Still here: there was nothing to move on to.
}

void movie_start(movie *m, struct wl_surface *surface, bool (*finished)(void)) {
    m->surface = surface;
    m->finished = finished;
    m->due = now_ns();
    show_frame(m);
}

void movie_wake(movie *m) {
    if (!m->surface || m->still) return;
    pthread_mutex_lock(&m->mutex);
    bool done = m->done;
    m->done = false;
    pthread_mutex_unlock(&m->mutex);
    if (!done) return;
    m->looped = m->result == GV_LOOPED;
    if (m->result != GV_FRAME && m->result != GV_LOOPED) {
        m->still = true;
        schedule_still(m);
        return;
    }
    uint64_t now = now_ns();
    if (now >= m->due)
        frame_due(m);
    else
        timer_set(&m->timer, m->due - now);
}

// --- State changes ---

void movie_set_hidden(movie *m, bool hidden) {
    if (m->hidden == hidden) return;
    m->hidden = hidden;
    resume(m);
}

void movie_set_paused(movie *m, bool paused) {
    if (m->paused == paused) return;
    m->paused = paused;
    resume(m);
}

void movie_set_slideshow(movie *m, bool slideshow) {
    if (m->slideshow == slideshow) return;
    m->slideshow = slideshow;
    schedule_still(m);
}
