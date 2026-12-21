#pragma once
#include "audio.h"
// Q13 normalized LMS. Duplicate the circular history to keep the inner loop linear.
#define TAPS 64
typedef struct {
    int16_t x[2*TAPS], w[TAPS];
    int32_t xdc, mdc, pos, power;
    unsigned envelope, near_hold, suppressed;
} Echo;
void echo_clean(Echo *ec, const int16_t *mic, const int16_t *speaker, int16_t *out);
