#!/bin/sh
# test/z80check/run.sh [z80check's arguments]: build the check for this computer and run it
set -e
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/ngpc-z80check.$$
# (NGPZ80_FAST_STEP: one at a time through the same code as the plugin's loop)
cc -O2 -w -DNGPZ80_ALL_BUS -DNGPZ80_FAST_STEP -I"$root/lib" -I"$root/src" -o "$out" "$here/z80check.c" "$root/src/ngpz80.c"
exec "$out" "$@"
