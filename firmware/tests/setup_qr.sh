#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -g \
  -Ifirmware/components/cabin_setup_qr/include -Ifirmware/components/cabin_setup_qr \
  firmware/components/cabin_setup_qr/setup_qr.c \
  firmware/components/cabin_setup_qr/qrcodegen.c firmware/tests/setup_qr_test.c \
  -o /tmp/cabin-host-tests/setup_qr_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/setup_qr_test
