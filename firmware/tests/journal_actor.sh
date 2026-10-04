#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -pedantic -ffunction-sections -fdata-sections \
  -fsanitize=address,undefined -g -DESP_PLATFORM \
  -Ifirmware/tests/journal_support -Ifirmware/main \
  -Ifirmware/components/cabin_journal/include -Ifirmware/components/cabin_record/include \
  -Ifirmware/components/cabin_core/include firmware/tests/journal_actor_test.c \
  firmware/components/cabin_journal/cabin_journal.c firmware/components/cabin_record/record.c \
  firmware/components/cabin_core/cabin_core.c -Wl,--gc-sections -lm -o /tmp/cabin-host-tests/journal_actor_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/journal_actor_test
