#!/bin/bash
# Runs the real achievement reader against a temporary SD card inside the desktop build image.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
docker run --rm -v "$root":/work:ro -w /work portzone-desktop-build bash -c '
    set -euo pipefail
    temporary=$(mktemp -d)
    trap '\''rm -rf "$temporary"'\'' EXIT
    g++ -std=c++17 -O1 -ffunction-sections -fdata-sections \
        -I src -I third_party/nlohmann -I third_party/tomlplusplus -I third_party/picosha2 \
        -I library/borealis/library/include -I library/borealis/library/lib/extern/fmt/include \
        tests/achievements.cpp src/achievements.cpp src/config.cpp src/files.cpp \
        -Wl,--gc-sections -pthread -o "$temporary/check"
    "$temporary/check" "$temporary/sd"
'
