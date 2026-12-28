# GifView

A small viewer for animated GIFs of any size, for macOS and Linux (Wayland). It reads and decodes one
frame at a time, so launch time and memory do not depend on file size.

## Use

| Action | Key | Toolbar |
|---|---|---|
| Previous / next GIF in the folder | ← / → | yes |
| Pause animation and slideshow | Space | yes |
| Slideshow: whole loops for at least 5 s, or 5 s for a still image | | yes |
| Order of files: by name, dates or size | | yes |
| Color behind transparent images | | yes |
| Full screen | macOS: ⌃⌘F, Linux: F or F11; Esc to leave | yes |
| Open files, close the window | ⌘O and ⌘W, Ctrl+O and Ctrl+W | |

macOS: the icon next to the file name can be dragged like the file itself.
⌘-click the name for a list of the enclosing folders. The second order is by
creation date.

Linux: the orders are name, date modified, date created and size.

The color behind transparent images can be white, black or that of the system.
White is the default because most GIFs were made for light pages. Like in
browsers, the background color inside the file is ignored.

To open GIFs with GifView by default on Linux:

    xdg-mime default gifview.desktop image/gif

Dates sort newest first and sizes largest first. The folder is first read when
you move to another file, not at launch.

## Build on macOS

    macos/bundle.sh          # runs clippy and creates build/GifView.app
    cargo test               # also compares with ImageIO on ../rgif/gifs
    tests/ui/run.py          # checks windows and toolbar of the built app

`macos/release.sh` runs the UI checks and creates a signed and notarized zip.
It needs a Developer ID Application certificate and a login saved with
`xcrun notarytool store-credentials gifview`.

Needs Rust and the Xcode command line tools. There are no crate dependencies.

## Build on Linux

    linux/install.sh            # runs clippy, then builds and installs to ~/.local
    linux/install.sh /usr/local # or to another prefix
    linux/install.sh --uninstall
    cargo test                  # also compares with ffmpeg on $GIF_SAMPLES
    tests/ui/run_linux.py       # checks windows and toolbar in a headless KWin
    linux/release.sh            # checks, then builds a tarball in a Debian 12 container

Building needs Rust, a C compiler, pkg-config, wayland-scanner and the
development files of wayland, xkbcommon, pango and dbus. There are no crate
dependencies.

Running needs a Wayland compositor with xdg-shell and viewporter, which all
current desktops have, and libwayland-client and libxkbcommon. Other libraries
are optional and loaded after the first frame is on screen: Pango and Cairo for
the toolbar, libdbus for the theme and the file dialog.

## Design

- `src/`: parser, LZW decoder and compositor in Rust (std only). `unsafe` is
  confined to the C interface in `src/ffi.rs` and one call in `src/main.rs`.
- `resources/`: app icons for macOS, Linux and Windows.
- `macos/`: Objective-C shell. Composed frames go to the window server as
  IOSurfaces, which scales them on the GPU.
- Files are read with `pread`, not `mmap`, so truncating an open file cannot
  crash the app.
- Decoding stops while a window is minimised or fully covered.

- `macos/movie.m` plays one file, `viewer.m` is a window with its toolbar,
  `folder.m` orders the files of a directory.
- The toolbar starts empty and gets its buttons after the first frame is on
  screen; creating them first delayed it by about 70 ms.

### Linux

- `linux/`: C shell that talks to the compositor directly. `movie.c`,
  `viewer.c` and `folder.c` correspond to the macOS files; `toolbar.c` draws
  the toolbar and menu, and `desktop.c` talks to the desktop portal.
- A GTK 4 window took about 130 ms to its first frame on the same machine and
  needed 50 to 100 MB.
- The image is a subsurface in shared memory, which the compositor scales on
  the GPU.
- Colors, font and accent come from the desktop portal and follow changes. On
  KDE these are the exact colors of the scheme, elsewhere a light or dark
  palette. The last colors and the order of files are kept in
  `~/.local/state/gifview`.
- KDE, wlroots and COSMIC draw the title bar. GNOME does not, so there the
  toolbar has the title and window buttons. `GIFVIEW_OWN_TITLE=1` forces this.
- Every window is a process of its own.
- Not supported: screen readers, and X11 without a Wayland compositor.

## Measurements

### Linux

Ryzen laptop with Radeon 680M, 20 launches per case in a headless KWin 6, from
process creation. Disk cache was warm. "Committed" is when the frame was handed
to the compositor, "presented" when KWin reported it as shown.

| File | Committed | Presented | Memory | CPU |
|---|---|---|---|---|
| 22 KB, 64x48 | 2.5 ms | 31 ms | 6 MB | 0% |
| 46 MB, 750x320 | 4.0 ms | 32 ms | 9 MB | 4% |
| 243 MB, 1920x1080 | 16.0 ms | 32 ms | 29 MB | 23% |

Memory is proportional (PSS). `linux/bench.py` repeats the measurements.

### macOS

These are from version 0.1.0 before the toolbar was added. The toolbar adds
about 20 ms to the first frame (122 to 143 ms in a side-by-side run) and 7 MB.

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
