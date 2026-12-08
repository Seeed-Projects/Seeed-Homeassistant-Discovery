#!/usr/bin/env bash
set -euo pipefail

test_dir="$(cd "$(dirname "$0")" && pwd)"
main_dir="$test_dir/../main"
test_binary="$(mktemp "${TMPDIR:-/tmp}/t1-zigbee-tests.XXXXXX")"
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -I "$main_dir" \
    "$test_dir/test_button_frames.c" "$main_dir"/device_profiles/*.c -lm -o "$test_binary"
"$test_binary"
