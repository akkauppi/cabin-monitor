#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
: "${IDF_PATH:?Activate the pinned ESP-IDF SDK before the wire integration test}"
mkdir -p /tmp/cabin-host-tests
cc -std=c11 -Wall -Wextra -Werror \
  -Ifirmware/main -Ifirmware/components/cabin_record/include -Ifirmware/components/cabin_core/include -Ifirmware/build/config \
  -I"$IDF_PATH/components/esp_common/include" -I"$IDF_PATH/components/json/cJSON" \
  firmware/tests/wire_test.c firmware/main/wire.c firmware/components/cabin_core/cabin_core.c \
  firmware/components/cabin_record/record.c \
  "$IDF_PATH/components/json/cJSON/cJSON.c" -lm -o /tmp/cabin-host-tests/wire_test
/tmp/cabin-host-tests/wire_test > /tmp/cabin-host-tests/wire.json
node --input-type=module -e '
import fs from "node:fs";
import {envelopeSchema, observationSchema} from "./packages/contracts/index.ts";
const envelope = envelopeSchema.parse(JSON.parse(fs.readFileSync("/tmp/cabin-host-tests/wire.json", "utf8")));
for (const record of envelope.records) observationSchema.parse(record);
console.log("PASS journal codec + C serializer: both profiles, measured/empty, all clock qualities accepted by shared v1 schema");
'
