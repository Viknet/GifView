// The window: shows a movie and moves through the files of its folder.
#pragma once
#include "movie.h"

// Opens the window. There is one per process.
void viewer_open(movie *m, const char *path);
// Something finished on another thread.
void viewer_wake(void);
