#!/bin/sh
# Turn the offsets from a lyroll crash backtrace into file:line.
#
# When lyroll crashes it prints a backtrace with bare offsets, because static
# functions have no dynamic symbol. Paste those offsets here:
#
#   ./scripts/where.sh 0x1207 0x156b 0x157b
#
# It prints the source line for each. The build must be the one that crashed
# (debug info included, which the default build has).
set -eu
cd "$(dirname "$0")/.."
binary=${LYROLL_BINARY:-./build/lyroll}
if [ ! -x "$binary" ]; then
  echo "no binary at $binary; build first with ./scripts/build.sh" >&2
  exit 1
fi
if [ "$#" -eq 0 ]; then
  echo "usage: $0 OFFSET [OFFSET...]   (e.g. $0 0x1207 0x156b)" >&2
  echo "Give the offsets printed by the crash backtrace." >&2
  exit 1
fi
for offset in "$@"; do
  printf '%s -> ' "$offset"
  # addr2line wants the offset relative to the object's load base, which is
  # exactly what the crash handler prints.
  addr2line --functions --demangle --pretty-print -e "$binary" "$offset"
done
