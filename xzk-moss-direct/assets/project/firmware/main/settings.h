#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    char ssid[33], pass[65], key[257], voice[97];
    uint8_t volume;
} Settings;
_Static_assert(sizeof(Settings) == 453, "USB setup packet");
bool settings_decode(Settings *out, const char *hex);
bool settings_valid(const Settings *s);

typedef struct {
    uint32_t since;
    bool raw, stable, released;
} Touch;
bool touch_pressed(Touch *t, bool active, uint32_t now);
