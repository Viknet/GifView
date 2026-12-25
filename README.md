# GifView

A small macOS viewer for animated GIFs of any size. It reads and decodes one
frame at a time, so launch time and memory do not depend on file size.

## Build

    macos/bundle.sh          # creates build/GifView.app
    cargo test               # also compares with ImageIO on ../rgif/gifs

Needs Rust and the Xcode command line tools. There are no crate dependencies.

## Design

- `src/`: parser, LZW decoder and compositor in Rust (std only). `unsafe` is
  confined to the C interface in `src/ffi.rs` and one call in `src/main.rs`.
- `macos/`: Objective-C shell. Composed frames go to the window server as
  IOSurfaces, which scales them on the GPU.
- Files are read with `pread`, not `mmap`, so truncating an open file cannot
  crash the app.
- Decoding stops while a window is minimised or fully covered.

A Linux port needs a new shell that uses `include/gifview.h`.

## Measurements

M1 Pro, macOS 27.4, 20 launches per case, from process creation to the first
frame being committed. Disk cache was warm.

| File | Median | p95 |
|---|---|---|
| 73 KB, 411x186 | 133.9 ms | 139.6 ms |
| 546 KB, 733x551 | 132.9 ms | 142.1 ms |
| 2 MB, 1024x1024 | 133.0 ms | 147.6 ms |
| 209 MB, 840x473 | 134.4 ms | 140.8 ms |

Nearly all of this is AppKit creating a window; decoding the first frame takes
0.1-2 ms.

A Metal version (palette lookup and blending in a shader) was compared on the
209 MB file and dropped:

| | First frame | Memory | CPU |
|---|---|---|---|
| Empty window | 134.0 ms | | |
| IOSurface | 129.0 ms | 26 MB | 7.2% |
| Metal | 126.1 ms | 33 MB | 9.5% |

The launch differences are within noise.

`macos/bench.py` repeats the measurements. Run it outside any sandbox: without
a real window server connection the times are far too low.
`GIFVIEW_TRACE=1` prints launch steps, and `gifview --bench-decode FILE`
measures decoding alone.

## License

MIT, see [LICENSE](LICENSE).
