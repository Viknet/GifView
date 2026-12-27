#!/bin/sh
# Builds build/GifView.app with an ad-hoc signature. Clippy warnings are errors.
set -eu
cd "$(dirname "$0")/.."
cargo clippy --all-targets -- -D warnings
cargo build --release
app=build/GifView.app
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp macos/Info.plist "$app/Contents/"
cp resources/macos/gifview.icns "$app/Contents/Resources/"
cp target/release/gifview "$app/Contents/MacOS/"
codesign --force --sign - "$app"
echo "$app"
