#pragma once
// Launch timing for GIFVIEW_TRACE=1; does nothing otherwise.
void trace(const char *event);
// The first frame was committed. With GIFVIEW_EXIT=1, ends the process.
void traceFirstFrame(void);
