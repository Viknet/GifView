#!/bin/sh
# Builds build/GifView.app with an ad-hoc signature.
set -eu
cd "$(dirname "$0")/.."
cargo build --release
app=build/GifView.app
rm -rf "$app"
mkdir -p "$app/Contents/MacOS"
cp macos/Info.plist "$app/Contents/"
cp target/release/gifview "$app/Contents/MacOS/"
codesign --force --sign - "$app"
echo "$app"
