#!/usr/bin/env bash
# Build and run the host test suite in both Release and Debug configurations.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
for cfg in Release Debug; do
    echo "=== $cfg ==="
    "$ROOT/scripts/build_host.sh" "$cfg"
done