#pragma once
#include "stream.h"

// RFC 6455, server -> client, no extensions negotiated. Keep the header
// and control body between TLS reads. Stream large data directly to play.c.
typedef struct {
    uint8_t header[10], control[125];
    unsigned have, length, used;
    uint32_t last_rx;
} Wire;
typedef bool (*Control)(void *ctx, int op, uint8_t *data, unsigned len);

bool wire_feed(Wire *w, Stream *s, Moss *m, const uint8_t *buf, size_t n,
               uint32_t now, Control control, void *ctx);
bool wire_stalled(const Wire *w, const Stream *s, uint32_t now);
