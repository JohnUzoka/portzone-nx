#!/bin/bash
# Checks persisted shortcut defaults in a temporary SD root; never changes the user's settings.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
docker run --rm -v "$root":/work:ro -w /work portzone-desktop-build bash -c '
    set -euo pipefail
    temporary=$(mktemp -d)
    trap '\''rm -rf "$temporary"'\'' EXIT
    g++ -std=c++17 -O1 -I src -I third_party/nlohmann \
        tests/shortcut_settings.cpp src/settings.cpp src/config.cpp -o "$temporary/check"
    "$temporary/check" "$temporary/sd"
'
