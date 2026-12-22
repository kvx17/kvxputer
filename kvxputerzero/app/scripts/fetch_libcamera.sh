#!/usr/bin/env bash
# Fetch a libcamera runtime + headers for a given version into
# .cache/libcamera/<tag>/, so the build can produce a camera plugin for that
# libcamera soname (see the libcamera detection in CMakeLists.txt).
#
# One plugin is built per tree found under .cache/libcamera/* plus the BSP's own
# libcamera, and the app dlopen's whichever matches the device at runtime. This is
# how a single package supports both libcamera 0.7 and 0.8 devices.
#
# Usage:
#   scripts/fetch_libcamera.sh 0.8.0+rpt20261104-1        # explicit version
#   scripts/fetch_libcamera.sh                            # list available versions
#
# The tag is the soname (e.g. 0.8), derived from the fetched library.
set -euo pipefail

ARCH="arm64"
POOL="https://archive.raspberrypi.com/debian/pool/main/libc/libcamera"
UA='Debian APT-HTTP/1.3'
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

if [[ $# -lt 1 ]]; then
  echo "Available libcamera versions in the Raspberry Pi archive:" >&2
  curl -fsSL -A "${UA}" "${POOL}/" \
    | grep -oE "libcamera0\.[0-9]+_[^\"<> ]*_${ARCH}\.deb" | sort -u >&2 || true
  echo >&2
  echo "Re-run with one of the version strings, e.g.:" >&2
  echo "  $0 0.8.0+rpt20261104-1" >&2
  exit 1
fi

VER="$1"
# Soname package name: libcamera0.8 for 0.8.x, etc.
MM="$(echo "${VER}" | grep -oE '^[0-9]+\.[0-9]+')"
RT_PKG="libcamera${MM}"

WORK="${ROOT}/.cache/libcamera/.work-${MM}"
DEST="${ROOT}/.cache/libcamera/${MM}"
rm -rf "${WORK}" "${DEST}"
mkdir -p "${WORK}/dl" "${DEST}"

echo "Fetching ${RT_PKG} and libcamera-dev ${VER} (${ARCH})…"
for pkg in "${RT_PKG}" "libcamera-dev"; do
  curl -fsSL -A "${UA}" -o "${WORK}/dl/${pkg}_${VER}_${ARCH}.deb" \
    "${POOL}/${pkg}_${VER}_${ARCH}.deb"
done

for deb in "${WORK}/dl"/*.deb; do
  ( cd "${DEST}" && ar x "${deb}" && tar xf data.tar.* && rm -f control.tar.* debian-binary data.tar.* )
done

echo
echo "Extracted into ${DEST}:"
find "${DEST}/usr/lib" -name 'libcamera*.so.*' 2>/dev/null | sort
if [[ -e "${DEST}/usr/include/libcamera/libcamera/camera.h" || -e "${DEST}/usr/include/libcamera/camera.h" ]]; then
  echo "headers: OK"
else
  echo "WARNING: libcamera headers not found under ${DEST}/usr/include" >&2
fi
rm -rf "${WORK}"
echo
echo "Next: cmake --preset cp0-cross   (it will report 'libcamera plugin tree: ${MM}')"
