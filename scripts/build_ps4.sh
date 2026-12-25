#!/usr/bin/env bash
set -euo pipefail
BUILD_TYPE="${1:-Release}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-/opt/OpenOrbis/PS4Toolchain}"
JOBS="${JOBS:-$(nproc 2>/dev/null || getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"
make -f Makefile.ps4 BUILD_TYPE="$BUILD_TYPE" -j"$JOBS" pkg
ls -lh "build/ps4/$BUILD_TYPE/eboot.bin" "build/ps4/$BUILD_TYPE/"*.pkg
