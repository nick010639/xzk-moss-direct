#pragma once
#include "audio.h"
#include <string.h>

// Single producer (AEC), single consumer (session). The caller serializes the
// short push/pop operations. The two power-of-two rings share one sequence.
// Only 240 ms of speech is useful after congestion, but losing even one DMA
// cursor could leave a reply waiting forever for a completion or stop receipt.
enum { CURSORS=128, MIC_RING=32, KEEP_MIC=24 };
typedef struct { uint32_t epoch, chunk, end; } Cursor;
typedef struct {
    uint32_t wr, rd;
    Cursor cursor[CURSORS];
    int16_t mic[MIC_RING][FRAME];
} CaptureHistory;
_Static_assert(KEEP_MIC<=MIC_RING && !(MIC_RING&(MIC_RING-1)) && !(CURSORS&(CURSORS-1)), "ring");
static inline unsigned history_size(const CaptureHistory *h) { return h->wr-h->rd; }
static inline bool history_push(CaptureHistory *h, const Render *f, const int16_t *mic) {
    if (history_size(h)>=CURSORS) return false;
    h->cursor[h->wr%CURSORS]=(Cursor){f->epoch,f->chunk,f->end_sample};
    memcpy(h->mic[h->wr%MIC_RING],mic,sizeof h->mic[0]);
    h->wr++;
    return true;
}
static inline bool history_pop(CaptureHistory *h, Capture *out) {
    if (!history_size(h)) return false;
    uint32_t seq=h->rd++;
    Cursor c=h->cursor[seq%CURSORS];
    out->sequence=seq;
    out->rendered.epoch=c.epoch;
    out->rendered.chunk=c.chunk;
    out->rendered.end_sample=c.end;
    out->stale=history_size(h)>=KEEP_MIC;
    if (!out->stale) memcpy(out->mic,h->mic[seq%MIC_RING],sizeof out->mic);
    return true;
}
