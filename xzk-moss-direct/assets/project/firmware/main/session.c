#include "session.h"
#include "wire.h"
#include "oled.h"
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <strings.h>
#include <sys/random.h>
#include "esp_crt_bundle.h"
#include "esp_transport_ssl.h"
#include "esp_transport_ws.h"
#include "esp_system.h"
#include "lwip/sockets.h"

#define HOST "api.mosi.cn"
#define PATH "/v1/realtime?model=moss-live-1.1"
#define FIN WS_TRANSPORT_OPCODES_FIN
#define BINARY WS_TRANSPORT_OPCODES_BINARY
#define TEXT WS_TRANSPORT_OPCODES_TEXT

// Single owner of TLS, protocol state and playback queue. DMA ISR only moves frames.
static Moss client;
static Stream input;
static Wire wire;
static uint8_t rx[1024];
static int16_t packet[4*FRAME];

// The USB task only sees independent counters. Do not expose text, IDs, keys
// or memory from the active TLS session. Keep the last snapshot until restart.
static atomic_uint trace[16];
static void snapshot(void) {
    const Conversation *s=&client.stats;
    const Player *p=&client.player;
    unsigned data[]={s->lead_ms,s->answered,s->no_response,s->interrupted,s->aborted,s->failed,
                     s->recovered,s->stops,p->stop_acks,p->complete_acks,p->discarded,p->buffered/16,
                     s->contexts,s->created,s->brief,s->outcome};
    _Static_assert(sizeof(data)/sizeof(*data)==sizeof(trace)/sizeof(*trace),"trace length");
    for (int i=0;i<16;i++) atomic_store_explicit(&trace[i],data[i],memory_order_relaxed);
}
void session_stats(char *dst, unsigned len) {
    snprintf(dst,len,"TRACE 018 %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n",
        trace[0],trace[1],trace[2],trace[3],trace[4],trace[5],trace[6],trace[7],
        trace[8],trace[9],trace[10],trace[11],trace[12],trace[13],trace[14],trace[15]);
}

// Counters span one physical touch, including its sole recovery attempt.
static atomic_uint waits, max_read, partial, attempts, restored, delay_ms;
static atomic_int read_result;
static atomic_uint retry_after;
enum { RECOVERY_WAIT_MS=6000, RECOVERY_DEADLINE_MS=12000 };

// Only keep a numeric delay, never the header or response body.
static void observe_header(void *ctx,const char *line,int len) {
    unsigned *seconds=ctx;
    if (len<=12 || strncasecmp(line,"Retry-After:",12)) return;
    int i=12;
    while (i<len && (line[i]==' ' || line[i]=='\t')) i++;
    unsigned value=0;
    int first=i;
    while (i<len && line[i]>='0' && line[i]<='9') {
        if (value>86400) return;
        value=value*10+(unsigned)(line[i++]-'0');
    }
    if (first==i) return;
    while (i<len && (line[i]==' ' || line[i]=='\t')) i++;
    if (i==len && value<=86400) *seconds=value;
}
static _Atomic(const char *) loss="none";
enum { TEST_OFF, TEST_AVAILABLE, TEST_REQUESTED };
static atomic_int test_state;
bool session_test_drop(void) {
    int expected=TEST_AVAILABLE;
    return atomic_compare_exchange_strong(&test_state,&expected,TEST_REQUESTED);
}
void network_stats(char *dst, unsigned len) {
    snprintf(dst,len,"NET 018 %s %d %u %u %u %u %u %u %u\n",atomic_load(&loss),
             read_result,waits,max_read,partial,attempts,restored,delay_ms,retry_after);
}

typedef struct {
    char id[SESSION_CAP];
    uint32_t lost, activity;
    bool retry;
} Recovery;

static bool expired(const Recovery *r,uint32_t now) {
    return r->retry && (now-r->lost>=RECOVERY_DEADLINE_MS || now-r->activity>=30000u);
}

// During live playback, coalesce whole masked WS messages, including receipts,
// into a single TLS write. Keep consuming inbound events under backpressure.
// The very same TLS connection owns the upgrade, WS reader and this writer.
static struct {
    uint8_t bytes[4096];
    size_t used;
    bool active, failed;
} out;

static bool enqueue(int op, const uint8_t *data, size_t n) {
    size_t hdr=n<=125 ? 6 : 8;
    if (out.failed || sizeof out.bytes-out.used<n+hdr) {
        out.failed=true;
        return false;
    }
    uint8_t *frame=out.bytes+out.used, *mask=frame+hdr-4;
    frame[0]=FIN|op;
    frame[1]=0x80|(n<=125 ? n : 126);
    if (n>125) { frame[2]=n>>8; frame[3]=n; }
    if (getrandom(mask,4,0)!=4) {
        out.failed=true;
        return false;
    }
    for (size_t i=0;i<n;i++) frame[hdr+i]=data[i]^mask[i%4];
    out.used+=hdr+n;
    return true;
}

static bool drain(esp_transport_handle_t tls, int wait_ms) {
    if (out.failed) return false;
    if (!out.used) return true;
    int ready=esp_transport_poll_write(tls,wait_ms);
    if (!ready && !wait_ms) return true;
    // A partial TLS write may have already put bytes on the wire. Never replay.
    if (ready<1 || esp_transport_write(tls,(char *)out.bytes,out.used,350)!=(int)out.used) {
        out.failed=true;
        return false;
    }
    out.used=0;
    return true;
}

static bool transmit(esp_transport_handle_t ws, int op, void *buffer, int n) {
    return esp_transport_ws_send_raw(ws,FIN|op,buffer,n,200)==n;
}

static bool send_text(void *ctx,const char *s) {
    if (out.active) return enqueue(TEXT,(const uint8_t *)s,strlen(s));
    // IDF masks in place, so never pass literals or ROM to send_raw.
    char copy[1024];
    size_t len=strlen(s);
    if (len>=sizeof copy) return false;
    memcpy(copy,s,len);
    return transmit(ctx,TEXT,copy,len);
}

static bool control(void *ws, int op, uint8_t *buf, unsigned n) {
    if (op==WS_TRANSPORT_OPCODES_PING) {
        if (transmit(ws,WS_TRANSPORT_OPCODES_PONG,buf,n)) return true;
        client.failure="send";
        return false;
    }
    if (op==WS_TRANSPORT_OPCODES_PONG) return true;
    if (op==WS_TRANSPORT_OPCODES_CLOSE) {
        transmit(ws,op,buf,n);
        if (client.stage!=CLOSING) {
            client.failure="remote";
            client.stage=ENDED;
            return false;
        }
        client.stage=ENDED;
        return true;
    }
    return false;
}

static bool receive(esp_transport_handle_t ws,esp_transport_handle_t tls,bool streaming) {
    // Keep IDF's upgrade buffer through the request/response handshake. After
    // session.updated the first live byte starts on a fresh WS frame boundary.
    uint32_t start=clock_ms();
    int n=esp_transport_read(streaming ? tls : ws,(char *)rx,sizeof rx,streaming ? 8 : 350);
    uint32_t now=clock_ms(), elapsed=now-start;
    if (elapsed>max_read) max_read=elapsed;
    if (n<0) {
        read_result=n;
        client.failure=!streaming?"handshake":n==ERR_TCP_TRANSPORT_CONNECTION_CLOSED_BY_FIN?"eof":"tlsread";
        return false;
    }
    if (streaming) {
        if (!n) { waits++; return true; }
        bool ok=wire_feed(&wire,&input,&client,rx,n,now,control,ws);
        if (wire.have) partial++;
        return ok;
    }
    int op=esp_transport_ws_get_read_opcode(ws);
    if (op==WS_TRANSPORT_OPCODES_NONE) return true;
    int length=esp_transport_ws_get_read_payload_len(ws);
    if (!n && length>0) return true;
    if (op>=8) return control(ws,op,rx,n);
    return stream_read(&input,&client,op,length,esp_transport_ws_get_fin_flag(ws),rx,n,clock_ms());
}

static bool transient(const char *e) {
    return e && (!strcmp(e,"test") || !strcmp(e,"poll") || !strcmp(e,"tlsread") || !strcmp(e,"eof") ||
                 !strcmp(e,"stalled") || !strcmp(e,"send") || !strcmp(e,"blocked"));
}

static const char *exchange(esp_transport_handle_t ws,esp_transport_handle_t tls,const Settings *cfg,Recovery *r) {
    memset(&input,0,sizeof input);
    if (cancelled()) return NULL;
    if (expired(r,clock_ms())) return "expired";
    if (!moss_attach(&client,cfg,send_text,ws,clock_ms(),r->retry?r->id:NULL)) return "connect";
    bool recording=false, streaming=false, listening=false;
    int frames=0;
    uint32_t last_frame=0, last_snapshot=0;
    const char *error=NULL;
    for (;;) {
        uint32_t now=clock_ms();
        if (now-last_snapshot>=250) { snapshot(); last_snapshot=now; }
        if (client.stage==ENDED) break;
        if (!streaming && expired(r,now)) { error="expired"; break; }
        if (client.stage==CLOSING) {
            if (now-client.changed>=2000) break;
        } else if (cancelled() || moss_idle(&client,now)) {
            test_state=TEST_OFF;
            if (recording) { audio_stop(); recording=false; }
            if (!drain(tls,350)) { error="send"; break; }
            out.active=false;
            state("closing");
            oled_face(FACE_WAIT);
            if (!moss_close(&client,now)) break;
        } else if (client.stage!=LIVE) {
            // Older deployments may not acknowledge this optional setting.
            if (client.stage==LEAD && now-client.changed>=1500 && !moss_persona(&client,now)) {
                error="send"; break;
            }
            if (now-client.changed>10000) { error="timeout"; break; }
        } else {
            if (!recording) {
                if (client.server_closing) { error="remote"; break; }
                if (r->retry) client.activity=r->activity;
                int fd=esp_transport_get_socket(ws);
                struct timeval limit={.tv_usec=80000};
                if (fd>=0) setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&limit,sizeof limit);
                if (esp_get_free_heap_size()<48000 || !audio_start()) { error="memory"; break; }
                recording=true;
                streaming=true;
                out.active=true;
                last_frame=now;
            }
            if (wire_stalled(&wire,&input,now)) { error="stalled"; break; }
            if (test_state==TEST_REQUESTED && !client.server_closing) {
                // As with an unexpected EOF, retire this actual TLS socket
                // without session.close. The normal bounded reconnect path owns
                // all cleanup and re-attachment. Never replay pending writes.
                error="test";
                break;
            }
            if (now-last_frame>850) { error=out.used>=1500 ? "blocked" : "audio"; break; }
            // Drain a burst before doing more TLS reads. Bound work per turn
            // so an interrupt from MOSS can still reach the playback queue.
            for (int burst=0; burst<16 && out.used<1500 && audio_ready(); burst++) {
                Capture cap;
                if (!audio_capture(&cap)) { error="overrun"; break; }
                last_frame=now;
                if (cap.rendered.chunk) {
                    client.activity=now;
                    oled_note_playback();
                }
                if (!play_ack(&client.player,&cap.rendered)) { error=out.failed?"send":"ack"; break; }
                // Suppress the INMP441 power-up transient. Send silence until ready.
                if (cap.sequence==35) {
                    if (cancelled()) break;
                    if (r->retry) { restored++; delay_ms=now-r->lost; }
                    listening=true;
                    state("live"); oled_face(FACE_LISTEN);
                    if (!r->retry && client.session_id[0] && !client.server_closing) test_state=TEST_AVAILABLE;
                }
                if (cap.stale) { frames=0; continue; }
                int16_t *clean=packet+frames*FRAME;
                memcpy(clean,cap.mic,sizeof cap.mic);
                if (cap.sequence<35) memset(clean,0,FRAME*sizeof(int16_t));
                if (++frames==4) {
                    if (!enqueue(BINARY,(const uint8_t *)packet,sizeof packet)) { error="send"; break; }
                    frames=0;
                    break;
                }
            }
            if (error) break;
            if (!play_pump(&client.player)) { error="play"; break; }
            if (!drain(tls,0)) { error="send"; break; }
        }
        int ready=esp_transport_poll_read(streaming ? tls : ws,recording ? (out.used<1500 && audio_ready()?0:3) : 35);
        if (ready<0) read_result=ready;
        if (ready<0 || (ready>0 && !receive(ws,tls,streaming))) {
            if (client.stage!=CLOSING)
                error=out.failed?"send":client.failure?client.failure:client.player.failure?client.player.failure:
                      ready<0?"poll":"stream";
            break;
        }
    }
    test_state=TEST_OFF;
    if (recording) audio_stop();
    out.active=false;
    if (transient(error)) {
        loss=error;
        if (listening && !r->retry && client.stage==LIVE && !client.server_closing &&
            client.session_id[0] && !cancelled() && !moss_idle(&client,clock_ms())) {
            strcpy(r->id,client.session_id);
            r->lost=clock_ms();
            r->activity=client.activity;
            state("recover");
            oled_face(FACE_WAIT);
        }
    } else if (error && !out.failed && client.stage!=ENDED && client.stage!=CLOSING && !client.server_closing)
        moss_close(&client,clock_ms());
    return error;
}

static const char *connection(const Settings *cfg,Recovery *r) {
    const char *error="connect";
    esp_transport_handle_t tls=esp_transport_ssl_init();
    if (!tls) return "memory";
    esp_transport_ssl_crt_bundle_attach(tls,esp_crt_bundle_attach);
    esp_transport_handle_t ws=esp_transport_ws_init(tls);
    if (!ws) { esp_transport_destroy(tls); return "memory"; }
    char auth[sizeof(cfg->key)+8];
    snprintf(auth,sizeof(auth),"Bearer %s",cfg->key);
    unsigned retry_hint=0;
    esp_transport_ws_config_t options={
        .header_hook=observe_header,.header_user_context=&retry_hint,
        .ws_path=PATH, .auth=auth, .propagate_control_frames=true
    };
    if (esp_transport_ws_set_config(ws,&options)==ESP_OK) {
        int connected=esp_transport_connect(ws,HOST,443,8000);
        int status=esp_transport_ws_get_upgrade_request_status(ws);
        esp_transport_ws_set_auth(ws,NULL);
        if ((status==401 || status==403)) error="auth";
        else if (status==429) { retry_after=retry_hint; error="limit"; }
        else if (!connected && status==101) {
            int fd=esp_transport_get_socket(ws);
            struct timeval io_limit={.tv_usec=220000};
            struct timeval send_limit={.tv_usec=350000};
            int yes=1;
            if (fd>=0) {
                setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&io_limit,sizeof io_limit);
                setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&send_limit,sizeof send_limit);
                setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&yes,sizeof yes);
            }
            error=exchange(ws,tls,cfg,r);
        }
    }
    esp_transport_close(ws);
    esp_transport_destroy(ws);
    esp_transport_destroy(tls);
    if (!r->retry || client.stage!=ATTACH) snapshot();
    memset(auth,0,sizeof auth);
    memset(&client,0,sizeof client);
    memset(&wire,0,sizeof wire);
    memset(&input,0,sizeof input);
    memset(packet,0,sizeof packet);
    memset(&out,0,sizeof out);
    memset(rx,0,sizeof rx);
    return error;
}

const char *session_run(const Settings *cfg) {
    Recovery r={0};
    test_state=TEST_OFF;
    loss="none";
    read_result=0;
    waits=max_read=partial=attempts=restored=delay_ms=retry_after=0;
    const char *error=connection(cfg,&r);
    if (r.id[0]) {
        // Release the previous transport first. Do not replay old audio or
        // receipts. Only resume the original, recently active conversation.
        r.retry=true;
        while (!cancelled() && !expired(&r,clock_ms()) && clock_ms()-r.lost<RECOVERY_WAIT_MS) session_pause(25);
        if (cancelled()) error=NULL;
        else if (expired(&r,clock_ms())) error="expired";
        else {
            attempts++;
            error=connection(cfg,&r);
        }
    }
    memset(&r,0,sizeof r);
    return error;
}
