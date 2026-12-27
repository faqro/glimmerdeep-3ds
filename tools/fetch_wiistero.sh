#!/usr/bin/env bash
# Linux / macOS / CI counterpart of tools/fetch_wiistero.ps1: downloads the pre-built Wiistero library for the 3DS (Trystero 0.27.0
# wire protocol) from the faqro/wiistero-homebrew release and unpacks it into netlib/ (include/, lib/ and wiistero.mk). Nothing is compiled.
#   tools/fetch_wiistero.sh [--force]
# To change version: set tag and sha256 (the `archive.sha256` field of the release's wiistero-<version>-3ds-armv6k.pack.json).
set -euo pipefail

tag="v0.27.0a10"
sha256="ba84f22ae30d6bfc82013650e23ca9c314d29ec5515b76b8295e4b36fe4d17b9"
repo="https://github.com/faqro/wiistero-homebrew"

asset="wiistero-${tag#v}-3ds-armv6k.tar.xz"
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
net="$root/netlib"
stamp="$net/.wiistero-pack"

if [[ "${1:-}" != "--force" && -f "$stamp" && "$(cat "$stamp")" == "$tag $sha256" && -f "$net/wiistero.mk" ]]; then
    echo "netlib is up to date: Wiistero $tag"
    exit 0
fi

mkdir -p "$net"
archive="$(mktemp)"
trap 'rm -f "$archive"' EXIT
curl -fsSL -o "$archive" "$repo/releases/download/$tag/$asset"
got="$(sha256sum "$archive" 2>/dev/null | cut -d' ' -f1 || shasum -a 256 "$archive" | cut -d' ' -f1)"
if [[ "$got" != "$sha256" ]]; then
    echo "SHA-256 of $asset is $got, expected $sha256 (was the tag $tag moved?)" >&2
    exit 1
fi

# Replace the previous contents (an older pack, or a pre-pack source build)
rm -rf "$net/include" "$net/lib" "$net/cmake" "$net/wiistero" "$net/build" "$net/wiistero.mk" \
       "$net/wiistero-pack.json" "$net/LICENSE" "$net/NOTICE.txt" "$net/build.log"
tar -xf "$archive" -C "$net"
echo "$tag $sha256" > "$stamp"
echo "netlib ready: Wiistero $tag from $repo"
