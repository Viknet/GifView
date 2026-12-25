// C interface of the Rust core. A gv_gif may be used from any thread, but
// only from one at a time.
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef struct gv_gif gv_gif;

enum { GV_FRAME = 0, GV_LOOPED = 1, GV_STILL = 2, GV_ERROR = -1 };

// Opens a file and reads its header. Returns NULL and writes a message to
// `error` on failure.
gv_gif *gv_open(const char *path, char *error, size_t error_size);
void gv_close(gv_gif *gif);
void gv_size(const gv_gif *gif, uint32_t *width, uint32_t *height);

// Decodes the next frame, looping forever. GV_FRAME: a frame is ready.
// GV_LOOPED: a frame is ready and it is the first one of another pass.
// GV_STILL: the file has one frame, which was already returned.
int gv_advance(gv_gif *gif, uint32_t *delay_ms);

// Composes the ready frame and copies the whole canvas as premultiplied BGRA.
// Call exactly once per ready frame.
void gv_compose(gv_gif *gif, void *pixels, size_t stride);
