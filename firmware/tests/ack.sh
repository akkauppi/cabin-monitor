#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
: "${IDF_PATH:?Activate the pinned ESP-IDF SDK before the ACK parser test}"
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -g \
  -Ifirmware/main -Ifirmware/components/cabin_record/include -Ifirmware/components/cabin_core/include \
  -I"$IDF_PATH/components/json/cJSON" \
  firmware/tests/ack_test.c firmware/main/ack.c \
  "$IDF_PATH/components/json/cJSON/cJSON.c" -lm -o /tmp/cabin-host-tests/ack_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/ack_test
