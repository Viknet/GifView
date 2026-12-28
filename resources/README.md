# App icon

| Path | Used by |
|---|---|
| `macos/gifview.icns` | `macos/bundle.sh` copies it into the app |
| `windows/gifview.ico` | Future Windows version |
| `linux/icons/hicolor/` | `linux/install.sh` installs them; same layout as `/usr/share/icons/hicolor` |
| `source/` | Drawings for macOS and Windows |

The Linux drawing is `linux/icons/hicolor/scalable/apps/gifview.svg`, which is
installed as it is. All three are the same drawing and differ only in `viewBox`:
macOS icons have a wider margin and Windows icons a narrower one. Apply changes
to all of them and export the `.icns`, `.ico` and `.png` files again.

The `.icns` leaves out 16 and 32 px on purpose. macOS 27 does not recognize the
standard icon shape in images that small and puts them on a grey tile; without
them it scales down a larger image instead.
