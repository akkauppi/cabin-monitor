#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -g \
  -Ifirmware/components/cabin_journal/include firmware/components/cabin_journal/cabin_journal.c \
  firmware/tests/journal_test.c -o /tmp/cabin-host-tests/journal_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/journal_test
