#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -g \
  -Ifirmware/components/cabin_core/include firmware/components/cabin_core/cabin_core.c \
  firmware/tests/core_test.c -lm -o /tmp/cabin-host-tests/core_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/core_test

sh firmware/tests/time.sh
sh firmware/tests/journal.sh
sh firmware/tests/journal_actor.sh
sh firmware/tests/upload_schedule.sh

sh firmware/tests/discovery.sh
sh firmware/tests/setup_qr.sh
sh firmware/tests/setup_socket.sh

sh firmware/tests/views.sh
