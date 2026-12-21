#pragma once
#include "moss.h"
typedef struct {
    int remaining, kind;
    size_t used;
    char text[8193];
} Stream;

// The ESP-IDF transport can split a single WebSocket frame across reads.
// FIN applies to the entire message and is independent of these short reads.
bool stream_read(Stream *s, Moss *m, int opcode, int length, bool fin,
                 const uint8_t *bytes, size_t n, uint32_t now);
