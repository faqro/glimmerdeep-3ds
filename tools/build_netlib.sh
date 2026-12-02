#!/usr/bin/env bash
# Linux / macOS / CI counterpart of tools/build_netlib.ps1: builds Wiistero (Trystero 0.27.0 wire protocol, tag v0.27.0a3) and its
# dependencies for the 3DS and collects the static libraries in netlib/lib/. Needs devkitPro (3ds-dev), CMake >= 3.21, Ninja and git.
#   tools/build_netlib.sh [--clean]
set -euo pipefail

tag="v0.27.0a3"
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
net="$root/netlib"
src="$net/wiistero"
export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
export PATH="$DEVKITPRO/devkitARM/bin:$DEVKITPRO/tools/bin:$PATH"

if [[ "${1:-}" == "--clean" ]]; then rm -rf "$net/build" "$net/lib"; fi
if [[ -d "$src" ]]; then
    # A checkout of another release (or one that was patched by hand) is replaced, together with everything built from it
    have="$(git -C "$src" describe --tags --exact-match 2>/dev/null || true)"
    if [[ "$have" != "$tag" || -n "$(git -C "$src" status --porcelain)" ]]; then
        echo "replacing Wiistero checkout ($have) with $tag"
        rm -rf "$src" "$net/build" "$net/lib"
    fi
fi
if [[ ! -d "$src" ]]; then
    git clone --depth 1 --branch "$tag" https://github.com/faqro/wiistero.git "$src"
fi
if [[ ! -f "$net/build/build.ninja" ]]; then
    cmake -S "$net" -B "$net/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        "-DCMAKE_TOOLCHAIN_FILE=$src/cmake/3DSToolchain.cmake"
fi
cmake --build "$net/build" -j"$(nproc 2>/dev/null || sysctl -n hw.ncpu)"

# Wiistero's wiistero_makefile target collects the ten static libraries and writes wiistero.mk (link order and --wrap options)
out="$net/build/wiistero-build/wiistero-3ds"
mkdir -p "$net/lib"
cp -f "$out"/lib/*.a "$net/lib/"
cp -f "$out/wiistero.mk" "$net/"
echo "netlib ready: $net/lib"