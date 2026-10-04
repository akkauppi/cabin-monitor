#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -g \
  -Ifirmware/components/cabin_core/include -Ifirmware/components/cabin_discovery/include \
  firmware/components/cabin_core/cabin_core.c firmware/components/cabin_discovery/discovery.c \
  firmware/tests/discovery_test.c -lm -o /tmp/cabin-host-tests/discovery_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/discovery_test
