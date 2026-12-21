#include "wire.h"
#include <string.h>

bool stream_read(Stream *s,Moss *m,int opcode,int length,bool fin,
                 const uint8_t *bytes,size_t n,uint32_t now) {
    if (length<0 || length>2*1024*1024) return false;
    if (!s->remaining) {
        if (!opcode) {
            if (!s->kind) return false;
        } else {
            if (s->kind || (opcode!=1 && opcode!=2)) return false;
            s->kind=opcode;
        }
        s->remaining=length;
    }
    if (n>(size_t)s->remaining) return false;
    s->remaining-=(int)n;
    bool end=fin && !s->remaining;
    int kind=s->kind;
    if (end) s->kind=0;
    if (kind==2)
        return m->stage==CLOSING || (m->stage==LIVE && play_feed(&m->player,bytes,n,end));
    if (n>=sizeof(s->text)-s->used) { m->failure="message"; return false; }
    if (memchr(bytes,0,n)) return false;
    memcpy(s->text+s->used,bytes,n);
    s->used+=n;
    if (!end) return true;
    s->text[s->used]=0;
    s->used=0;
    return moss_text(m,s->text,now);
}

static bool bad_frame(Moss *m) {
    m->failure="frame";
    return false;
}

bool wire_stalled(const Wire *w, const Stream *s, uint32_t now) {
    return (w->have || s->kind) && now-w->last_rx>=4000u;
}

bool wire_feed(Wire *w, Stream *s, Moss *m, const uint8_t *buf, size_t n,
               uint32_t now, Control control, void *ctx) {
    while (n) {
        while (w->have<2 && n) { w->header[w->have++]=*buf++; n--; }
        if (w->have<2) { w->last_rx=now; return true; }
        uint8_t tag=w->header[0], size=w->header[1];
        int op=tag&15;
        bool fin=(tag&128)!=0;
        if ((tag&112) || (size&128) || (op>2 && op<8) || op>10 ||
            (op>=8 && (!fin || size>125)) || (op==8 && size==1)) return bad_frame(m);
        unsigned hdr=size==127 ? 10 : size==126 ? 4 : 2;
        while (w->have<hdr && n) { w->header[w->have++]=*buf++; n--; }
        if (w->have<hdr) { w->last_rx=now; return true; }
        if (!w->used) {
            uint64_t len=size;
            if (hdr>2) {
                len=0;
                for (unsigned i=2;i<hdr;i++) len=(len<<8)|w->header[i];
                if (len<126 || (hdr==10 && len<=65535) || len>2*1024*1024) return bad_frame(m);
            }
            w->length=(unsigned)len;
        }
        size_t part=w->length-w->used;
        if (part>n) part=n;
        if (op>=8) {
            if (part) memcpy(w->control+w->used,buf,part);
            if (w->used+part==w->length && !control(ctx,op,w->control,w->length)) return false;
        } else {
            w->last_rx=now;
            if ((part || !w->length) && !stream_read(s,m,op,w->length,fin,buf,part,now)) return false;
        }
        w->used+=part;
        buf+=part;
        n-=part;
        if (w->used==w->length) w->used=w->have=0;
        else w->last_rx=now;
        if (m->stage==ENDED) return true;
    }
    return true;
}
