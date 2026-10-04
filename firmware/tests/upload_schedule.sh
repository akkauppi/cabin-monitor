#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -g \
  -Ifirmware/main firmware/main/upload_schedule.c firmware/tests/upload_schedule_test.c \
  -o /tmp/cabin-host-tests/upload_schedule_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/upload_schedule_test
