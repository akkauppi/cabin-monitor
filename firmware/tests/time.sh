#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -g \
  -Ifirmware/components/cabin_time/include firmware/components/cabin_time/cabin_time.c \
  firmware/tests/time_test.c -o /tmp/cabin-host-tests/time_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" TZ=Europe/Helsinki /tmp/cabin-host-tests/time_test
cc -std=c11 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -g \
  -Ifirmware/tests/time_support -Ifirmware/components/cabin_board/include \
  -Ifirmware/components/cabin_time/include firmware/components/cabin_time/cabin_time.c \
  firmware/components/cabin_board/rtc.c firmware/tests/time_rtc_test.c \
  -o /tmp/cabin-host-tests/time_rtc_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/time_rtc_test
