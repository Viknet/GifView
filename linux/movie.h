// Playback of one open file. A thread decodes one frame ahead of the display.
// All functions are for the main thread.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <wayland-client.h>

typedef struct movie movie;

// Starts decoding the first frame immediately; needs no Wayland connection.
movie *movie_new(const char *path);
// Blocks until the first frame is ready. Returns an error message or NULL.
const char *movie_wait(movie *m);
void movie_size(const movie *m, int *width, int *height);

// Shows the first frame, even if paused, and starts playing.
//
// `finished` is called at the end of every pass over the file, once it has
// played for at least 5 s; during a slideshow also for still images, 5 s after
// showing them. It returns true if it freed the movie.
void movie_start(movie *m, struct wl_surface *surface, bool (*finished)(void));

void movie_set_hidden(movie *m, bool hidden);
void movie_set_paused(movie *m, bool paused);
void movie_set_slideshow(movie *m, bool slideshow);
// Call when the main loop was woken: a frame may have been prepared.
void movie_wake(movie *m);
void movie_free(movie *m);
