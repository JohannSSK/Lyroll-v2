#!/bin/sh
# Build, then run the app. Extra arguments are passed to lyroll.
set -eu
cd "$(dirname "$0")/.."
./scripts/build.sh
exec ./build/lyroll "$@"
