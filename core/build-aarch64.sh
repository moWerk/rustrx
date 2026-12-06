#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Cross-build librustrx.so for SailfishOS (aarch64, glibc >= 2.38) on a Linux
# host with rustup and cargo-zigbuild. Run from core/. Output:
# target/aarch64-unknown-linux-gnu/release/librustrx.so
#
# Native calls (docs/CALLS.md "Native calls") link LiveKit's prebuilt
# libwebrtc, whose C++ glue (webrtc-sys, and every other C++ of the build,
# such as the cxx crate's) is compiled against the libc++ inside that
# libwebrtc (Chromium's own), with clang 21 or newer (CLANGXX, default
# clang++-21, else clang++). The archive is downloaded once into
# RUSTRX_CACHE (default ~/.cache/rustrx), checked against the sha256 below
# and handed on as LK_CUSTOM_WEBRTC, so the build checks what it links and
# runs offline after the first time (review 11, 20).
#
# SAILFISH_SYSROOT is a Sailfish SDK target's root, the target's whole
# usr/include (C headers, glib's) and its usr/lib64 with glib-2.0/ and
# libpulse.so (pulseaudio-devel), e.g.
# ~/SailfishOS/mersdk/targets/SailfishOS-5.1.0.11-aarch64.default. On a host
# whose SDK keeps its targets inside the build engine, copy them out from
# the engine's build shell:
#   sfdk -c target=SailfishOS-5.1.0.11-aarch64 build-shell sh -c 'cd <target root> &&
#       tar -chf <a shared folder>/sysroot.tar usr/include usr/lib64/glib-2.0 usr/lib64/libpulse.so*'
# and unpack that tar as SAILFISH_SYSROOT. The link stays zig's.
set -eu
export PATH="$HOME/.cargo/bin:$HOME/sailfish-build/tools/zig:$PATH"
# lld emits no build-id by default; rpmbuild's debuginfo pass wants one.
export RUSTFLAGS="${RUSTFLAGS:-} -C link-arg=-Wl,--build-id=sha1"

CLANGXX="${CLANGXX:-$(command -v clang++-21 || command -v clang++ || true)}"
[ -n "$CLANGXX" ] || { echo "clang++ (21 or newer) is needed for native calls (CLANGXX)" >&2; exit 1; }
SAILFISH_SYSROOT="${SAILFISH_SYSROOT:-$HOME/SailfishOS/mersdk/targets/SailfishOS-5.1.0.11-aarch64.default}"
[ -d "$SAILFISH_SYSROOT/usr/include/glib-2.0" ] || { echo "no glib headers in SAILFISH_SYSROOT=$SAILFISH_SYSROOT" >&2; exit 1; }
# the call's sound links libpulse (rtc_audio.rs, libpulse-binding): the
# target's, from its pulseaudio-devel
[ -e "$SAILFISH_SYSROOT/usr/lib64/libpulse.so" ] || { echo "no libpulse.so in SAILFISH_SYSROOT=$SAILFISH_SYSROOT/usr/lib64 (the target's pulseaudio-devel)" >&2; exit 1; }
# LiveKit's libwebrtc for aarch64, pinned: the tag webrtc-sys-build names
# and the archive's sha256 (verified 2026-12-06)
WEBRTC_TAG=webrtc-a545de4
WEBRTC_SHA256=e87dff71422c5cb1470f6cf00ecc4ad6964e746c5039831b7206b946b5d13c5f
cache="${RUSTRX_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/rustrx}/$WEBRTC_TAG"
zip="$cache/webrtc-linux-arm64-release.zip"
if [ ! -f "$cache/linux-arm64-release/webrtc.ninja" ]; then
    mkdir -p "$cache"
    if [ ! -f "$zip" ]; then
        curl -fL -o "$zip.part" "https://github.com/livekit/rust-sdks/releases/download/$WEBRTC_TAG/webrtc-linux-arm64-release.zip"
        mv "$zip.part" "$zip"
    fi
    echo "$WEBRTC_SHA256  $zip" | sha256sum -c - >/dev/null || { echo "libwebrtc archive: wrong sha256, removed: $zip" >&2; rm -f "$zip"; exit 1; }
    rm -rf "$cache/linux-arm64-release"
    (cd "$cache" && unzip -q "$zip")
fi
export LK_CUSTOM_WEBRTC="$cache/linux-arm64-release"
lc="$LK_CUSTOM_WEBRTC/include"

# cargo-zigbuild sets the target's C++ compiler to zig's; webrtc-sys needs
# clang's, and checks CXX's version before it builds. Every C++ file of the
# build compiles against libwebrtc's libc++ (its headers first, the target's
# C headers from the sysroot), with the defines of its webrtc.ninja
export CXX="$CLANGXX" CXX_aarch64_unknown_linux_gnu="$CLANGXX"
export CXXFLAGS_aarch64_unknown_linux_gnu="--target=aarch64-linux-gnu --sysroot=$SAILFISH_SYSROOT -nostdinc++ \
-isystem $lc/third_party/libc++/src/include -isystem $lc/third_party/libc++abi/src/include \
-isystem $lc/buildtools/third_party/libc++ -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE \
-D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS -D_LIBCPP_INSTRUMENTED_WITH_ASAN=0"
pc="$(pwd)/target/glib-pc"
mkdir -p "$pc"
inc="$SAILFISH_SYSROOT/usr/include"
for m in glib-2.0 gobject-2.0 gio-2.0; do
    printf 'Name: %s\nDescription: headers only (build-aarch64.sh)\nVersion: 2\nCflags: -I%s -I%s -I%s\nLibs:\n' \
        "$m" "$inc/glib-2.0" "$SAILFISH_SYSROOT/usr/lib64/glib-2.0/include" "$inc/gio-unix-2.0" > "$pc/$m.pc"
done
# libpulse to link against, no headers (the binding declares the C API)
printf 'Name: libpulse\nDescription: link only (build-aarch64.sh)\nVersion: 17.0\nLibs: -L%s -lpulse\nCflags:\n' \
    "$SAILFISH_SYSROOT/usr/lib64" > "$pc/libpulse.pc"
export PKG_CONFIG_ALLOW_CROSS=1 PKG_CONFIG_LIBDIR="$pc"

# --locked: Cargo.lock is part of the tree; a build that would change it fails.
# Toolchain used for the releases: rustc 1.99.1, zig 0.17.1, cargo-zigbuild;
# clang 21 for native calls.
exec cargo zigbuild --locked --release --target aarch64-unknown-linux-gnu.2.38 "$@"
