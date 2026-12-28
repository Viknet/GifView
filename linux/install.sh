#!/bin/sh
# Installs GifView with its icons and desktop entry, so file managers offer it
# for GIFs. In a source folder it is built first; Clippy warnings are errors.
#
# usage: linux/install.sh [--uninstall] [PREFIX]    (default: ~/.local)
set -eu
cd "$(dirname "$0")/.."
action=install
if [ "${1:-}" = --uninstall ]; then
    action=uninstall
    shift
fi
prefix=${1:-$HOME/.local}
icons=resources/linux/icons/hicolor

if [ $action = install ]; then
    program=gifview  # In a downloaded release.
    if [ -f Cargo.toml ]; then
        cargo clippy --all-targets -- -D warnings
        cargo build --release
        program=target/release/gifview
    fi
    install -Dm755 $program "$prefix/bin/gifview"
    # With the full path, because ~/.local/bin is not always in PATH.
    mkdir -p "$prefix/share/applications"
    sed "s|^Exec=gifview|Exec=\"$prefix/bin/gifview\"|" linux/gifview.desktop >"$prefix/share/applications/gifview.desktop"
else
    rm -f "$prefix/bin/gifview" "$prefix/share/applications/gifview.desktop"
fi
(cd $icons && find . -name 'gifview.*') | while read -r icon; do
    if [ $action = install ]; then
        install -Dm644 "$icons/$icon" "$prefix/share/icons/hicolor/$icon"
    else
        rm -f "$prefix/share/icons/hicolor/$icon"
    fi
done

# Caches; desktops without these tools do not need them.
update-desktop-database "$prefix/share/applications" 2>/dev/null || true
touch -c "$prefix/share/icons/hicolor" 2>/dev/null || true
echo "$action finished: $prefix"
