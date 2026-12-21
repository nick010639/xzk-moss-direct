#pragma once
#include "play.h"
#include "settings.h"

typedef enum { ATTACH, VOICE, MEDIA, LEAD, PERSONA, LIVE, CLOSING, ENDED } Stage;
#define SESSION_CAP 193
typedef struct {
    unsigned lead_ms, answered, no_response, interrupted, aborted, failed, recovered, stops;
    unsigned contexts, created, brief, outcome;  // 0 pending/unknown, 1 response, 2 no_response
} Conversation;
typedef struct {
    Player player;
    Stage stage;
    const Settings *cfg;
    uint32_t changed, activity;
    Conversation stats;
    const char *failure;
    char session_id[SESSION_CAP];
    bool server_closing;
} Moss;

bool moss_begin(Moss *m, const Settings *cfg, TextOut send, void *ctx, uint32_t now);
bool moss_attach(Moss *m, const Settings *cfg, TextOut send, void *ctx, uint32_t now, const char *previous);
bool moss_text(Moss *m, const char *message, uint32_t now);
bool moss_persona(Moss *m, uint32_t now);
bool moss_idle(const Moss *m, uint32_t now);
bool moss_close(Moss *m, uint32_t now);
