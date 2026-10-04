#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Ifirmware/main -Ifirmware/components/cabin_board/include -Ifirmware/tests/time_support \
  firmware/tests/views_test.c firmware/main/views.c firmware/components/cabin_board/text.c \
  -lm -o /tmp/cabin-host-tests/views_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/views_test
