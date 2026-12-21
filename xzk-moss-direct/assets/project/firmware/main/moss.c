#include "moss.h"
#include "cJSON.h"
#include <stdio.h>
#include <string.h>

static bool request(Moss *m, Stage stage, uint32_t now, const char *text) {
    m->stage=stage;
    m->changed=now;
    return m->player.send(m->player.ctx,text);
}

bool moss_begin(Moss *m, const Settings *cfg, TextOut send, void *ctx, uint32_t now) {
    return moss_attach(m,cfg,send,ctx,now,NULL);
}

static bool valid_atom(const char *s,size_t limit) {
    if (!s || !*s || strlen(s)>=limit) return false;
    for (;*s;s++) if (*s<33 || *s>126 || *s=='"' || *s=='\\') return false;
    return true;
}

bool moss_attach(Moss *m, const Settings *cfg, TextOut send, void *ctx, uint32_t now, const char *previous) {
    m->cfg=cfg;
    m->activity=now;
    m->failure=NULL;
    m->stats=(Conversation){0};
    m->server_closing=false;
    memset(m->session_id,0,sizeof m->session_id);
    if (!settings_valid(cfg)) return false;
    play_init(&m->player,cfg->volume,send,ctx);
    if (previous) {
        if (!valid_atom(previous,SESSION_CAP)) return false;
        strcpy(m->session_id,previous);
        char msg[SESSION_CAP+64];
        snprintf(msg,sizeof msg,"{\"action\":\"attach_session\",\"session_id\":\"%s\"}",previous);
        return request(m,ATTACH,now,msg);
    }
    return request(m,ATTACH,now,"{\"action\":\"attach_session\",\"session_id\":null}");
}

static const cJSON *field(const cJSON *obj, const char *name) {
    return cJSON_GetObjectItemCaseSensitive(obj,name);
}
static const char *str(const cJSON *obj,const char *name) {
    const cJSON *v=field(obj,name);
    return cJSON_IsString(v) ? v->valuestring : "";
}
static bool valid_id(const char *s) {
    return valid_atom(s,ID_CAP);
}
static bool media(Moss *m, uint32_t now) {
    return request(m,MEDIA,now,
        "{\"action\":\"media.configure\",\"playback\":\"client\","
        "\"output_audio\":{\"format\":\"pcm16\",\"sample_rate\":16000},"
        "\"input_audio\":{\"format\":\"pcm16\"}}");
}
static bool fail(Moss *m,const char *reason) {
    m->failure=reason;
    return false;
}
bool moss_persona(Moss *m, uint32_t now) {
    return request(m,PERSONA,now,
        "{\"action\":\"session.update\",\"session\":{"
        "\"persona\":{\"name\":\"小纸壳机器人\",\"prompt\":\"你叫小纸壳机器人，朋友叫你小纸壳。"
        "你是纸板做的小探险家，热情、胆大、想象力丰富，偶尔承认自己有点怕水。\"},"
        "\"instructions\":\"用普通话像朋友一样聊天。简单问题简短回答。讲故事、数数和讲解时按要求说完整。"
        "被打断换题时直接接着最新的话题讲，不要只说好或重复确认。\"}}");
}

static bool handle(Moss *m, const cJSON *root,uint32_t now) {
    const char *action=str(root,"action");
    const cJSON *d=field(root,"data");
    const cJSON *err=field(d,"error");
    if (!*action) return fail(m,"protocol");
    if (!strcmp(action,"session.closing")) {
        m->server_closing=true;
        return true;
    }
    if (!strcmp(action,"session.closed")) {
        bool expected=m->stage==CLOSING;
        m->stage=ENDED;
        return expected || fail(m,"remote");
    }
    if (m->stage==CLOSING) return true;
    if (!strcmp(action,"error")) {
        const char *code=str(err,"code");
        if (m->stage==LEAD && (!strcmp(code,"unsupported_control") || !strcmp(code,"invalid_public_request")))
            return moss_persona(m,now);
        if (m->stage==LIVE && (!strcmp(code,"unknown_response") || !strcmp(code,"response_queue_full"))) {
            // A single stale/cancelled or queued request is not a socket failure.
            // Do not retry it or infer which audio to drop from an unkeyed error.
            m->stats.recovered++;
            return true;
        }
    }
    if (m->stage==LIVE && (!strcmp(action,"response.interrupted") || !strcmp(action,"response.ended"))) {
        const char *status=str(d,"status");
        bool interrupt=!strcmp(action,"response.interrupted");
        if (interrupt) m->stats.interrupted++;
        else if (!strcmp(status,"aborted")) m->stats.aborted++;
        else if (!strcmp(status,"failed")) m->stats.failed++;
        else return true; // completed is NOT an audio.done or a DMA completion
        const char *run=str(d,"run_id"), *turn=str(d,"turn_id");
        if ((*run && !valid_id(run)) || (*turn && !valid_id(turn))) return fail(m,"protocol");
        return play_interrupted(&m->player,run,turn);
    }
    if (!strcmp(action,"error") || (err && !cJSON_IsNull(err) && !cJSON_IsFalse(err)
        && !(cJSON_IsString(err) && !err->valuestring[0])))
        return fail(m,m->stage==VOICE ? "voice" : "service");
    if (m->stage==ATTACH && !strcmp(action,"session_attached")) {
        const char *id=str(d,"session_id");
        if (m->session_id[0] && strcmp(m->session_id,id)) return fail(m,"resumeid");
        if (valid_atom(id,SESSION_CAP)) strcpy(m->session_id,id);
        if (!m->cfg->voice[0]) return media(m,now);
        char buf[192];
        snprintf(buf,sizeof buf,"{\"action\":\"change_voice\",\"voice_name\":\"%s\"}",m->cfg->voice);
        return request(m,VOICE,now,buf);
    }
    if (m->stage==VOICE && !strcmp(action,"voice_changed")) {
        if (strcmp(str(d,"name"),m->cfg->voice)) return fail(m,"voice");
        return media(m,now);
    }
    if (m->stage==MEDIA && !strcmp(action,"media.configured")) {
        const cJSON *out=field(d,"output_audio"), *in=field(d,"input_audio");
        const cJSON *channels=field(out,"channels");
        if (strcmp(str(out,"format"),"pcm16") || cJSON_GetNumberValue(field(out,"sample_rate"))!=16000 ||
            (channels && cJSON_GetNumberValue(channels)!=1) ||
            (in && (strcmp(str(in,"format"),"pcm16") ||
                (field(in,"sample_rate") && cJSON_GetNumberValue(field(in,"sample_rate"))!=16000))))
            return fail(m,"media");
        return request(m,LEAD,now,"{\"action\":\"media.output.configure\",\"delivery_lead_ms\":800}");
    }
    if (!strcmp(action,"media.output.configured")) {
        double ms=cJSON_GetNumberValue(field(d,"delivery_lead_ms"));
        if (ms>=300 && ms<=10000) m->stats.lead_ms=(unsigned)ms;
        return m->stage!=LEAD || moss_persona(m,now);
    }
    if (m->stage==PERSONA && !strcmp(action,"session.updated")) {
        if (!cJSON_IsObject(d)) return fail(m,"protocol");
        m->activity=now;
        return request(m,LIVE,now,"{\"action\":\"mic_state\",\"enabled\":true}");
    }
    if (m->stage!=LIVE) return true;
    if (!strcmp(action,"input.speech.started")) {
        m->stats.outcome=0;
        audio_speech(true);
    }
    if (!strcmp(action,"input.speech.stopped")) audio_speech(false);
    if (!strcmp(action,"input.completed")) {
        const char *outcome=str(d,"outcome");
        if (!strcmp(outcome,"no_response")) { m->stats.no_response++; m->stats.outcome=2; }
        else if (!strcmp(outcome,"response")) { m->stats.answered++; m->stats.outcome=1; }
    }
    if (!strcmp(action,"response.created")) {
        m->stats.created++;
        if (!strcmp(str(d,"kind"),"backchannel")) m->stats.brief++;
    }
    if (!strcmp(action,"input.speech.started") || !strcmp(action,"input.speech.stopped") ||
        !strcmp(action,"input.transcript.done") || !strcmp(action,"input.transcript.updated") ||
        !strcmp(action,"input.completed") || !strcmp(action,"response.created") ||
        !strcmp(action,"response.audio.started")) {
        m->activity=now;
    } else if (!strcmp(action,"response.audio.context") || !strcmp(action,"response.audio.done") ||
               !strcmp(action,"response.audio.stop")) {
        const char *run=str(d,"run_id"), *turn=str(d,"turn_id");
        if (!valid_id(run) || !valid_id(turn)) return fail(m,"protocol");
        Key key={0};
        strcpy(key.run,run);
        strcpy(key.turn,turn);
        m->activity=now;
        if (!strcmp(action,"response.audio.context")) {
            const char *chunk=str(d,"chunk_id");
            if (!valid_id(chunk)) return fail(m,"protocol");
            m->stats.contexts++;
            return play_context(&m->player,key,chunk);
        }
        if (!strcmp(action,"response.audio.stop")) m->stats.stops++;
        return play_end(&m->player,key,!strcmp(action,"response.audio.stop"));
    }
    return true;
}

bool moss_text(Moss *m, const char *message, uint32_t now) {
    cJSON *json=cJSON_ParseWithOpts(message,NULL,true);
    bool ok=json ? handle(m,json,now) : fail(m,"protocol");
    cJSON_Delete(json);
    return ok;
}

bool moss_idle(const Moss *m, uint32_t now) {
    // Count actual playback and speech events, never pings or outgoing silence.
    return m->stage==LIVE && now-m->activity >= 30000u;
}
bool moss_close(Moss *m, uint32_t now) {
    return request(m,CLOSING,now,"{\"action\":\"session.close\"}");
}
