#!/bin/sh
# Checks GifView and builds build/GifView-VERSION-linux-ARCH.tar.gz. The
# program is built in a Debian 12 container, so that it runs on older systems.
#
# Needs podman, and what tests/ui/run_linux.py needs. $PODMAN can add options,
# such as "podman --storage-driver vfs" where overlay is not supported.
set -eu
cd "$(dirname "$0")/.."
cargo clippy --all-targets -- -D warnings
cargo test
version=$(sed -n 's/^version = "\(.*\)"/\1/p' Cargo.toml)
name=GifView-$version-linux-$(uname -m)

# The source is read-only; everything that is built goes to build/linux.
mkdir -p build/linux
${PODMAN:-podman} run --rm --network host --security-opt label=disable -v "$PWD:/source:ro" -v "$PWD/build/linux:/target" -w /source \
    docker.io/library/rust:1-slim-bookworm sh -euc '
        apt-get -qq update
        apt-get -qq install -y pkg-config libwayland-dev libxkbcommon-dev libpango1.0-dev libdbus-1-dev >/dev/null
        cargo build --release --locked --target-dir /target'
GIFVIEW=build/linux/release/gifview tests/ui/run_linux.py

rm -rf "build/$name"
mkdir -p "build/$name/linux" "build/$name/resources/linux"
cp build/linux/release/gifview LICENSE README.md "build/$name/"
cp linux/install.sh linux/gifview.desktop "build/$name/linux/"
cp -r resources/linux/icons "build/$name/resources/linux/"
tar -C build --owner=0 --group=0 -czf "build/$name.tar.gz" "$name"
rm -r "build/$name"
echo "build/$name.tar.gz"
