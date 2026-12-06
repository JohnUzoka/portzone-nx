#!/bin/bash
# Checks permanent forwarder target recognition without console services or SD writes.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
docker run --rm -v "$root":/work:ro -w /work portzone-desktop-build bash -c '
    set -euo pipefail
    temporary=$(mktemp -d)
    trap '\''rm -rf "$temporary"'\'' EXIT
    g++ -std=c++17 -O1 -I src \
        tests/forwarder_target.cpp src/forwarder/target.cpp -o "$temporary/check"
    "$temporary/check"
'
