#!/bin/sh
set -eu

root_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
binary=$(mktemp)
trap 'rm -f "$binary"' EXIT HUP INT TERM

cc -std=c11 -Wall -Wextra -Werror -pedantic \
  -I"$root_dir/components/svx_wire" \
  "$root_dir/components/svx_wire/svx_wire.c" \
  "$root_dir/tests/test_svx_wire.c" \
  -o "$binary"
"$binary"
