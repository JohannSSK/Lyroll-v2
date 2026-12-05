#!/bin/sh
# Build, then run all unit tests.
set -eu
cd "$(dirname "$0")/.."
./scripts/build.sh
meson test -C build --print-errorlogs
