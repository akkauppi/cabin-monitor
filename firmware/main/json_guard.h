#pragma once
#include "cJSON.h"
#include <stdbool.h>
#include <stddef.h>
/* Bound recursive parser stack before inspecting any untrusted JSON tree. */
static inline cJSON *cabin_json_parse(const char *text, size_t maximum) {
    if (!text) return NULL;
    bool string = false, escaped = false;
    unsigned depth = 0;
    for (size_t i = 0; i <= maximum; ++i) {
        char c = text[i];
        if (!c) return !string && !depth ? cJSON_ParseWithOpts(text, NULL, true) : NULL;
        if (string) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') string = false;
        } else if (c == '"') string = true;
        else if (c == '{' || c == '[') { if (++depth > 8) return NULL; }
        else if (c == '}' || c == ']') { if (!depth) return NULL; --depth; }
    }
    return NULL;
}
