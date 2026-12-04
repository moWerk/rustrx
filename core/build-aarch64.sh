#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Cross-build librustrx.so for SailfishOS (aarch64, glibc >= 2.38) on a Linux
# host with rustup and cargo-zigbuild. Run from core/. Output:
# target/aarch64-unknown-linux-gnu/release/librustrx.so
#
# Native calls (docs/CALLS.md "Native calls") link LiveKit's prebuilt
# libwebrtc, whose C++ glue (webrtc-sys) is built against Chromium's own
# libc++: that takes clang 21 or newer (CLANGXX, default clang++-21, else
# clang++), and glib's headers for the target, taken from a Sailfish SDK
# target (SAILFISH_SYSROOT, e.g.
# ~/SailfishOS/mersdk/targets/SailfishOS-5.1.0.11-aarch64.default). Only
# glib's directories are handed on: the target's whole usr/include ahead of
# Chromium's libc++ breaks its headers. The link stays zig's.
set -eu
export PATH="$HOME/.cargo/bin:$HOME/sailfish-build/tools/zig:$PATH"
# lld emits no build-id by default; rpmbuild's debuginfo pass wants one.
export RUSTFLAGS="${RUSTFLAGS:-} -C link-arg=-Wl,--build-id=sha1"

CLANGXX="${CLANGXX:-$(command -v clang++-21 || command -v clang++ || true)}"
[ -n "$CLANGXX" ] || { echo "clang++ (21 or newer) is needed for native calls (CLANGXX)" >&2; exit 1; }
SAILFISH_SYSROOT="${SAILFISH_SYSROOT:-$HOME/SailfishOS/mersdk/targets/SailfishOS-5.1.0.11-aarch64.default}"
[ -d "$SAILFISH_SYSROOT/usr/include/glib-2.0" ] || { echo "no glib headers in SAILFISH_SYSROOT=$SAILFISH_SYSROOT" >&2; exit 1; }
# cargo-zigbuild sets the target's C++ compiler to zig's; webrtc-sys needs
# clang's, and checks CXX's version before it builds
export CXX="$CLANGXX" CXX_aarch64_unknown_linux_gnu="$CLANGXX"
export CXXFLAGS_aarch64_unknown_linux_gnu="--target=aarch64-linux-gnu"
pc="$(pwd)/target/glib-pc"
mkdir -p "$pc"
inc="$SAILFISH_SYSROOT/usr/include"
for m in glib-2.0 gobject-2.0 gio-2.0; do
    printf 'Name: %s\nDescription: headers only (build-aarch64.sh)\nVersion: 2\nCflags: -I%s -I%s -I%s\nLibs:\n' \
        "$m" "$inc/glib-2.0" "$SAILFISH_SYSROOT/usr/lib64/glib-2.0/include" "$inc/gio-unix-2.0" > "$pc/$m.pc"
done
export PKG_CONFIG_ALLOW_CROSS=1 PKG_CONFIG_LIBDIR="$pc"

# --locked: Cargo.lock is part of the tree; a build that would change it fails.
# Toolchain used for the releases: rustc 1.99.1, zig 0.17.1, cargo-zigbuild;
# clang 21 for native calls.
exec cargo zigbuild --locked --release --target aarch64-unknown-linux-gnu.2.38 "$@"
