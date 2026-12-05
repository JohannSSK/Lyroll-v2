#!/bin/sh
# Configure (first time) and compile. Run from anywhere.
set -eu
cd "$(dirname "$0")/.."
[ -d build ] || meson setup build
meson compile -C build
