#include "play.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define SAMPLES (2*CACHE_BYTES)
static const int16_t step_size[] = {
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,
    66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,
    371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,
    1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,
    5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,
    18500,20350,22385,24623,27086,29794,32767
};
static int decode(Codec *c, unsigned v) {
    static const int8_t delta[] = {-1,-1,-1,-1,2,4,6,8};
    int s = step_size[c->idx];
    int value = (s>>3) + ((v&4)?s:0) + ((v&2)?s>>1:0) + ((v&1)?s>>2:0);
    c->sample += (v&8) ? -value : value;
    if (c->sample < -32768) c->sample = -32768;
    if (c->sample > 32767) c->sample = 32767;
    c->idx += delta[v&7];
    if (c->idx < 0) c->idx = 0;
    if (c->idx > 88) c->idx = 88;
    return c->sample;
}
static unsigned encode(Codec *c, int sample) {
    int d = sample - c->sample;
    int v = abs(d)*4/step_size[c->idx];
    unsigned code = (d<0 ? 8 : 0) | (v>7 ? 7 : v);
    decode(c,code);
    return code;
}
static bool same(const Key *a, const Key *b) {
    return !strcmp(a->run,b->run) && !strcmp(a->turn,b->turn);
}
static Reply *at(Player *p, unsigned index) {
    return &p->replies[(p->head+index)%2];
}
static Chunk *part(Reply *r, unsigned index) {
    return &r->chunks[(r->first+index)%CHUNKS];
}
static Closed *closed(Player *p, const Key *k) {
    for (unsigned i=0;i<RECENT;i++) if (same(&p->closed[i].key,k)) return &p->closed[i];
    return NULL;
}
static Reply *find_reply(Player *p, const Key *k) {
    for (unsigned i=0;i<p->count;i++) if (same(&at(p,i)->key,k)) return at(p,i);
    return NULL;
}
static bool fail(Player *p, const char *reason) {
    p->failure=reason;
    return false;
}

static bool receipt(Player *p, const Key *k, const char *action, const char *extra) {
    // IDs validated as printable, unescaped atoms by moss.c.
    char out[512];
    int n = snprintf(out,sizeof(out),
        "{\"action\":\"playback.%s\",\"run_id\":\"%s\",\"turn_id\":\"%s\"%s}",
        action, k->run, k->turn, extra);
    if (n<=0 || (size_t)n>=sizeof(out) || !p->send(p->ctx,out)) return fail(p,"send");
    if (!strcmp(action,"stopped")) p->stop_acks++;
    if (!strcmp(action,"completed")) p->complete_acks++;
    return true;
}

static void remember(Player *p, const Key *key, bool stopped) {
    p->closed[p->closed_at++ % RECENT]=(Closed){.key=*key,.stopped=stopped};
}
static void retire(Player *p, Reply *r) {
    remember(p,&r->key,r->report_stop);
    if (r==at(p,0)) p->head ^= 1;
    p->count--;
}

static bool settle(Player *p) {
    while (p->count) {
        Reply *r = at(p,0);
        while (r->count) {
            Chunk *c = part(r,0);
            if (!c->sealed || c->played != c->samples) return true;
            char extra[128];
            snprintf(extra,sizeof(extra),",\"chunk_id\":\"%s\"",c->id);
            if ((!r->stopping || r->report_stop) && !receipt(p,&r->key,"chunk.completed",extra)) return false;
            r->first = (r->first+1)%CHUNKS;
            r->count--;
        }
        if (!r->done || r->stopping) break;
        if (!receipt(p,&r->key,"completed","")) return false;
        retire(p,r);
    }
    return true;
}
void play_init(Player *p, unsigned volume, TextOut send, void *ctx) {
    memset(p,0,sizeof(*p));
    p->volume = volume;
    p->epoch = 1;
    p->send = send;
    p->ctx = ctx;
}

bool play_context(Player *p, Key key, const char *id) {
    // A cancelled context may have no binary payload at all. A fresh context
    // then owns the next binary message. Never overwrite a live pairing.
    if ((p->pending && !p->discard) || !*id || strlen(id)>=ID_CAP) return fail(p,"pair");
    p->pending = true;
    p->half = -1;
    Reply *r = find_reply(p,&key);
    p->discard = closed(p,&key) || (r && r->stopping);
    if (p->discard) { p->discarded++; return true; }
    if (!r) {
        if (p->count==2) return fail(p,"replies");
        r=at(p,p->count++);
        memset(r,0,sizeof(*r));
        r->key=key;
    }
    if (r!=at(p,p->count-1) || r->done) return fail(p,"order");
    if (r->count==CHUNKS) return fail(p,"chunks");
    Chunk *c = part(r,r->count++);
    *c = (Chunk){.token=++p->next_token};
    strcpy(c->id,id);
    return true;
}

bool play_feed(Player *p, const uint8_t *data, size_t size, bool last) {
    if (!p->pending) return fail(p,"pair");
    p->pending = !last;
    if (p->discard) return true;
    Reply *r = at(p,p->count-1);
    Chunk *c = part(r,r->count-1);
    for (size_t i=0; i<size; ++i) {
        if (p->half < 0) { p->half = data[i]; continue; }
        if (p->buffered >= SAMPLES) return fail(p,"cache");
        int16_t sample = (int16_t)((data[i]<<8) | p->half);
        p->half = -1;
        unsigned v = encode(&r->encoder,sample);
        uint8_t *b = &p->cache[p->wr/2];
        if (p->wr&1) *b = (*b & 15) | (v<<4);
        else *b = (*b & 240) | v;
        p->wr = (p->wr+1)%SAMPLES;
        p->buffered++;
        r->unread++;
        c->samples++;
    }
    if (!last) return true;
    if (p->half >= 0) return fail(p,"pair");
    c->sealed = true;
    return settle(p);
}

static bool finish_stop(Player *p, Reply *r) {
    if (r->report_stop) {
        char extra[64];
        unsigned ms = r->count ? part(r,0)->played/16 : 0;
        snprintf(extra,sizeof(extra),",\"played_audio_ms\":%u",ms);
        if (!receipt(p,&r->key,"stopped",extra)) return false;
    }
    retire(p,r);
    return settle(p);
}

static bool cancel_reply(Player *p, Reply *r, bool report) {
    if (report) r->report_stop=true;
    if (r->stopping) return true;
    r->stopping = true;
    if (p->pending && !p->discard && r==at(p,p->count-1)) {
        p->discard = true;
        p->discarded++;
    }
    p->buffered -= r->unread;
    if (r!=at(p,0)) {
        p->wr = (p->wr+SAMPLES-r->unread)%SAMPLES;
        return finish_stop(p,r);
    }
    // Stop feeding this reply immediately. Anything already in DMA can still
    // play. Wait for the first actual frame of the next epoch before reporting.
    p->rd = (p->rd+r->unread)%SAMPLES;
    r->unread = 0;
    bool in_flight=false;
    for (unsigned i=0;i<r->count;i++)
        if (part(r,i)->sent>part(r,i)->played) in_flight=true;
    if (!in_flight) return finish_stop(p,r);
    Render flush = {.epoch=++p->epoch};
    return audio_render(&flush);
}

bool play_end(Player *p, Key key, bool stop) {
    Closed *old=closed(p,&key);
    if (old && (!stop || old->stopped)) return true;
    Reply *r=find_reply(p,&key);
    if (!r) {
        // A stop can precede the first chunk or cross our final completion.
        // No DMA is outstanding for this key, never flush the other reply.
        if (!receipt(p,&key,stop?"stopped":"completed",stop?",\"played_audio_ms\":0":"")) return false;
        if (old) old->stopped=true;
        else remember(p,&key,stop);
        return true;
    }
    if (stop) return cancel_reply(p,r,true);
    if (r->stopping) return true;
    if (p->pending && !p->discard && r==at(p,p->count-1)) return fail(p,"pair");
    r->done = true;
    return settle(p);
}

bool play_interrupted(Player *p, const char *run, const char *turn) {
    // A terminal event is not a new audio.stop. Match only the named run.
    if (!*run) return true;
    for (unsigned i=0;i<p->count;i++) {
        Reply *r=at(p,i);
        if (!strcmp(r->key.run,run) && (!*turn || !strcmp(r->key.turn,turn)))
            return cancel_reply(p,r,false);
    }
    if (*turn) {
        Key key={0};
        if (strlen(run)>=ID_CAP || strlen(turn)>=ID_CAP) return false;
        strcpy(key.run,run);
        strcpy(key.turn,turn);
        if (!closed(p,&key)) remember(p,&key,false);
    }
    return true;
}

bool play_pump(Player *p) {
    if (!p->count) return true;
    Reply *r = at(p,0);
    if (r->stopping) return true;
    for (unsigned i=0; i<r->count; ++i) {
        Chunk *c = part(r,i);
        while (c->sent < c->samples) {
            if (!audio_space()) return true;
            unsigned n = c->samples-c->sent;
            if (n<FRAME && !c->sealed) return true;
            if (n>FRAME) n = FRAME;
            if (n>p->buffered || n>r->unread) return false;
            Render f = {.epoch=p->epoch, .chunk=c->token, .end_sample=c->sent+n};
            Codec decoder = r->decoder;
            unsigned pos = p->rd;
            for (unsigned j=0; j<n; ++j) {
                unsigned v = p->cache[pos/2] >> ((pos&1)*4);
                f.pcm[j] = decode(&decoder,v&15)*(int)p->volume/100;
                pos = (pos+1)%SAMPLES;
            }
            if (!audio_render(&f)) return true; // hardware queue full
            p->rd = pos;
            r->decoder = decoder;
            c->sent += n;
            r->unread -= n;
            p->buffered -= n;
        }
    }
    return true;
}
bool play_ack(Player *p, const Render *f) {
    if (!p->count) return f->chunk==0;
    Reply *r = at(p,0);
    if (r->stopping && f->epoch==p->epoch) {
        return finish_stop(p,r);
    }
    if (!f->chunk) return true;
    if (!r->count || f->epoch != p->epoch - (unsigned)r->stopping) return false;
    Chunk *c = part(r,0);
    if (f->chunk!=c->token || f->end_sample<=c->played || f->end_sample>c->sent) return false;
    c->played = f->end_sample;
    return settle(p);
}
