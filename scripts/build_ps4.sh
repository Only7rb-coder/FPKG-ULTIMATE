#!/usr/bin/env bash
set -euo pipefail
BUILD_TYPE="${1:-Release}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
export OO_PS4_TOOLCHAIN="${OO_PS4_TOOLCHAIN:-/opt/OpenOrbis/PS4Toolchain}"
make -f Makefile.ps4 BUILD_TYPE="$BUILD_TYPE" -j"$(nproc)" pkg
ls -lh "build/ps4/$BUILD_TYPE/eboot.bin" "build/ps4/$BUILD_TYPE/"*.pkg
