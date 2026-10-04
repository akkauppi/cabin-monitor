#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
: "${IDF_PATH:?Activate the pinned ESP-IDF SDK before the setup form test}"
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  -Ifirmware/main -Ifirmware/components/cabin_board/include -Ifirmware/components/cabin_core/include -Ifirmware/build/config \
  -I"$IDF_PATH/components/esp_common/include" -I"$IDF_PATH/components/json/cJSON" \
  -I"$IDF_PATH/components/nvs_flash/include" \
  firmware/tests/setup_test.c firmware/main/setup_form.c firmware/main/config.c firmware/main/cloud_discovery.c firmware/components/cabin_board/text.c \
  "$IDF_PATH/components/json/cJSON/cJSON.c" -lm -o /tmp/cabin-host-tests/setup_test
ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0}" /tmp/cabin-host-tests/setup_test
