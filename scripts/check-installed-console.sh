#!/bin/bash
# Checks shared binary paths and per-console installations in an isolated SD root.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
docker run --rm -v "$root":/work:ro -w /work portzone-desktop-build bash -c '
    set -euo pipefail
    temporary=$(mktemp -d)
    trap '\''rm -rf "$temporary"'\'' EXIT
    g++ -std=c++17 -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections \
        -I src -I third_party/nlohmann -I library/borealis/library/include \
        -DBRLS_RESOURCES=\"/work/resources/\" -I library/borealis/library/lib/extern/fmt/include \
        tests/installed_console.cpp src/state.cpp src/catalog.cpp src/config.cpp -o "$temporary/check"
    "$temporary/check" "$temporary/sd"
'
