#!/bin/sh
set -eu

root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT

"${CC:-cc}" -std=c99 -Wall -Wextra -Werror -I"$root/src/inc" -I"$root/src/main" \
	"$root/src/main/console_input_buffer.c" "$root/test/console_input_buffer_test.c" \
	-o "$test_dir/console_input_buffer_test"
"$test_dir/console_input_buffer_test"
