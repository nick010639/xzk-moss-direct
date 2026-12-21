#include "settings.h"
#include <string.h>

static bool field(const char *s, size_t size, bool token) {
    const char *limit = s + size;
    const char *end = memchr(s, 0, size);
    if (!end) return false;
    for (; s < end; ++s) {
        unsigned c = (unsigned char)*s;
        if (c < 32 || c == 127 || (token && (c < 33 || c > 126 || c == '"' || c == '\\'))) return false;
    }
    while (++end < limit) if (*end) return false;
    return true;
}

bool settings_valid(const Settings *s) {
    if (!s->ssid[0] || !s->key[0] || s->volume < 5 || s->volume > 65) return false;
    if (!field(s->ssid, sizeof s->ssid, false) || !field(s->pass, sizeof s->pass, false)
        || !field(s->key, sizeof s->key, true) || !field(s->voice, sizeof s->voice, true)) return false;
    return strlen(s->pass) >= 8 && strlen(s->pass) <= 63;
}

static int digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool settings_decode(Settings *out, const char *hex) {
    // Fixed-width UTF-8 fields, trailing CRC-32 in little-endian order.
    if (strlen(hex) != 2*(sizeof(*out)+4)) return false;
    uint32_t crc = 0xffffffff, expected = 0;
    for (size_t i = 0; i < sizeof(*out)+4; ++i) {
        int a = digit(hex[2*i]), b = digit(hex[2*i+1]);
        if (a < 0 || b < 0) return false;
        uint8_t v = (a<<4) | b;
        if (i >= sizeof(*out)) {
            expected |= (uint32_t)v << (8*(i-sizeof(*out)));
            continue;
        }
        ((uint8_t*)out)[i] = v;
        crc ^= v;
        for (unsigned j = 0; j < 8; ++j) crc = (crc>>1) ^ ((crc&1) ? 0xedb88320u : 0);
    }
    return ~crc == expected && settings_valid(out);
}

bool touch_pressed(Touch *t, bool active, uint32_t now) {
    if (t->raw != active) {
        t->raw = active;
        t->since = now;
    }
    if (now - t->since < 60) return false;
    if (!active) {
        t->stable = false;
        t->released = true;
    } else if (!t->stable && t->released) {
        t->stable = true;
        t->released = false;
        return true;
    }
    return false;
}
