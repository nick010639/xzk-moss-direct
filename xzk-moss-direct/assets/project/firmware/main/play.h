#pragma once
#include "audio.h"
#include <stddef.h>

// Only this callback and audio_render touch I/O. Host tests use the same queue.
typedef bool (*TextOut)(void *ctx, const char *text);
#define ID_CAP 97
#define CHUNKS 48
#define CACHE_BYTES (48*1024)
#define RECENT 12
typedef struct { int sample, idx; } Codec;
typedef struct { char run[ID_CAP], turn[ID_CAP]; } Key;
typedef struct {
    char id[ID_CAP];
    uint32_t token, samples, sent, played;
    bool sealed;
} Chunk;
typedef struct {
    Key key;
    Chunk chunks[CHUNKS];
    unsigned first, count, unread;
    Codec encoder, decoder;
    bool done, stopping, report_stop;
} Reply;
typedef struct { Key key; bool stopped; } Closed;
typedef struct {
    Reply replies[2];
    Closed closed[RECENT];
    unsigned closed_at, head, count, epoch, next_token, volume;
    uint8_t cache[CACHE_BYTES];  // internal IMA ADPCM only, MOSS always gets PCM16
    unsigned rd, wr, buffered;
    int half;
    bool pending, discard;
    unsigned stop_acks, complete_acks, discarded;
    const char *failure;
    TextOut send;
    void *ctx;
} Player;

void play_init(Player *p, unsigned volume, TextOut send, void *ctx);
bool play_context(Player *p, Key key, const char *id);
bool play_feed(Player *p, const uint8_t *data, size_t size, bool last);
bool play_end(Player *p, Key key, bool stop);
bool play_interrupted(Player *p, const char *run, const char *turn);
bool play_pump(Player *p);
bool play_ack(Player *p, const Render *actual);
