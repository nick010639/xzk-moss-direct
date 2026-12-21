#include "echo.h"
#include <stdlib.h>

static inline int clamp(int x, int bound) {
    return x > bound ? bound : (x < -bound ? -bound : x);
}

static inline int hp(int value, int32_t *dc) {
    *dc += value - (*dc >> 6);
    return clamp(value - (*dc >> 6), 32767);
}

// The reference is the actual post-volume I2S output, including underrun silence.
// All arithmetic in the sample loop is integer, no FFT or floating-point runtime.
void echo_clean(Echo *ec, const int16_t *mic, const int16_t *speaker, int16_t *out) {
    unsigned residual = 0, predicted = 0, reference = 0;
    for (int i=0; i<FRAME; i++) {
        int m = hp(mic[i], &ec->mdc);
        int r = hp(speaker[i], &ec->xdc);
        reference += abs(r);
        // Divide by 16 so max history power is 64*2048*2048, within int32.
        int x = r >> 4;
        ec->pos = (ec->pos - 1) & (TAPS-1);
        int16_t *h = ec->x + ec->pos;
        ec->power += x*x - h[0]*h[0];
        h[0] = h[TAPS] = x;
        if (ec->power < 32) {
            out[i] = m;
            residual += abs(m);
            continue;
        }
        // Two 32-tap sums fit in int32, even at 32 * 32767 * 2048.
        int32_t lo=0,hi=0;
        for (int j=0; j<32; ++j) {
            lo += ec->w[j]*h[j];
            hi += ec->w[j+32]*h[j+32];
        }
        int estimate = clamp(((lo>>1)+(hi>>1))>>8,32767);
        int err = clamp(m-estimate, 32767);
        out[i] = err;
        residual += abs(err);
        predicted += abs(estimate);
        // Slow adaptation on large near-end transients. Update every 4 samples.
        if ((i & 3) || ec->power < 1250) continue;
        int gain = clamp(err, 4*(abs(estimate)+abs(r))+640);
        int step = (gain * 32768) / (ec->power + 12000);
        for (int j=0; j<TAPS; ++j) {
            int update = step*h[j];
            int delta = (update + 128) >> 8;
            ec->w[j] = clamp(ec->w[j]+delta,32767);
        }
    }
    // Compare what remains with the estimated loudspeaker leak in this frame.
    // A short, decaying envelope also covers reflections after a syllable.
    // Use no fixed mute window: a new local voice can open the path immediately.
    unsigned tail=ec->envelope*3/4;
    ec->envelope=predicted>tail ? predicted : tail;
    unsigned far=predicted>tail/4 ? predicted : tail/4;
    if (ec->near_hold) ec->near_hold--;
    if (far<24*FRAME && reference<25*FRAME) return;
    unsigned ratio=(residual*256u)/(far+16*FRAME);
    if (ratio>=104 && residual>=70*FRAME) ec->near_hold=15;
    // During likely local speech use only the gentle v0.1.5 suppression.
    // Preserve the next 150 ms of the syllable even if the speaker gets louder.
    if (ec->near_hold) {
        if (reference<=25*FRAME || predicted<=residual) return;
        ratio=residual*256u/predicted;
    }
    if (ratio>=256) return;
    unsigned gain=64+192*ratio/256;
    if (!ec->near_hold && ratio<128) gain=ratio<=48 ? 12 : 12+(ratio-48)*148/80;
    if (gain<=64) ec->suppressed++;
    for (int i=0; i<FRAME; ++i) out[i]=(out[i]*(int)gain)>>8;
}
