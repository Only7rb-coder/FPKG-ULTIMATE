#!/usr/bin/env bash
set -euo pipefail
BUILD_TYPE="${1:-Release}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BDIR="$ROOT/build/host/$BUILD_TYPE"

cmake -S "$ROOT" -B "$BDIR" -DCMAKE_BUILD_TYPE="$BUILD_TYPE"
cmake --build "$BDIR" -j"$(nproc 2>/dev/null || echo 4)"
ctest --test-dir "$BDIR" --output-on-failure
echo "Host $BUILD_TYPE build and tests succeeded: $BDIR/pkgi_ultimate"
