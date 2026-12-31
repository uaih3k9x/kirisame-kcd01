#include "kcd.h"
#include <string.h>

static const char digits[]="0123456789ABCDEF";
static const char *const actions[ACTION_COUNT]={
    "PLAY_PAUSE","CUE","SET_CUE","PREV","NEXT","TIME","MODE","TEXT",
    "FRAME_PLUS","FRAME_MINUS","STOP","DRIVE"
};

uint8_t crc8(const char *p, size_t n) {
    uint8_t c=0;
    while (n--) {
        c^=(uint8_t)*p++;
        for (unsigned j=0;j<8;j++) c=(uint8_t)((c<<1)^((c&128)?7:0));
    }
    return c;
}

void panel_init(panel_t *p) {
    memset(p,0,sizeof(*p));
    p->player.state=ST_EMPTY;
}

bool panel_online(const panel_t *p, uint32_t now) {
    return p->seen_state && now-p->last_state_ms<1500;
}

void panel_tick(panel_t *p, uint32_t now) {
    if (p->ack==PENDING && now-p->last_key_ms>=500) p->ack=TIMED_OUT;
}

size_t panel_key(panel_t *p, enum action a, uint32_t now, char out[MAX_KEY_FRAME]) {
    if ((unsigned)a>=ACTION_COUNT) return 0;
    unsigned x=p->next_key++;
    size_t n=0;
    out[n++]='@'; out[n++]='K'; out[n++]=',';
    if (x>=100) out[n++]=digits[x/100];
    if (x>=10) out[n++]=digits[(x/10)%10];
    out[n++]=digits[x%10]; out[n++]=',';
    for (const char *s=actions[a]; *s;) out[n++]=*s++;
    uint8_t c=crc8(out+1,n-1);
    out[n++]='*'; out[n++]=digits[c>>4]; out[n++]=digits[c&15]; out[n++]='\n';
    out[n]=0;
    p->last_key_ms=now;
    p->ack=PENDING;
    return n;
}

static int hex(char c) {
    if (c>='0' && c<='9') return c-'0';
    if (c>='A' && c<='F') return c-'A'+10;
    return -1;
}

static int number(const char *s,int limit) {
    int v=0;
    if (!*s) return -1;
    while (*s) {
        if (*s<'0' || *s>'9') return -1;
        v=v*10+(*s++-'0');
        if (v>limit) return -1;
    }
    return v;
}

static int index_of(const char *s,const char *const *names) {
    for (int i=0;names[i];i++) if (!strcmp(s,names[i])) return i;
    return -1;
}

/* Validate complete Unicode scalars. Reject NUL because rows are C strings. */
static bool utf8(const uint8_t *s,size_t n) {
    for (size_t i=0;i<n;) {
        unsigned c=s[i++];
        if (!c) return false;
        if (c<128) continue;
        if (c<194 || c>244) return false;
        unsigned more=c<224?1:c<240?2:3;
        if (n-i<more) return false;
        if ((c==224 && s[i]<160) || (c==237 && s[i]>=160) ||
            (c==240 && s[i]<144) || (c==244 && s[i]>=144)) return false;
        while (more--) if ((s[i++]&192)!=128) return false;
    }
    return true;
}

static bool process(panel_t *p,uint32_t now) {
    if (p->used<4) return false;
    size_t n=p->used-3;
    char *s=p->rx;
    int h=hex(s[n+1]),l=hex(s[n+2]);
    if (s[n]!='*' || h<0 || l<0 || crc8(s,n)!=16*h+l) return false;
    s[n]=0;
    char *f[7]={s};
    unsigned nf=1;
    for (size_t i=0;i<n;i++) if (s[i]==',') {
        if (nf>=7) return false;
        s[i]=0; f[nf++]=s+i+1;
    }
    if (nf<3 || f[0][1]) return false;
    int id=number(f[1],255);
    if (id<0) return false;
    if (*s=='S' && nf==7) {
        static const char *const states[]={"PLAY","PAUSE","CUE","STOP","EMPTY",NULL};
        static const char *const modes[]={"ALL","ONE","RND",NULL};
        int track=number(f[2],99),pos=number(f[3],449999),total=number(f[4],449999);
        int st=index_of(f[5],states),md=index_of(f[6],modes);
        if (track<0 || pos<0 || total<0 || st<0 || md<0) return false;
        p->player=(player_t){pos,total,id,track,st,md};
        p->last_state_ms=now; p->seen_state=true;
        return true;
    }
    if (*s=='A' && nf==3) {
        bool ok=!strcmp(f[2],"OK");
        if (!ok && strcmp(f[2],"ERR")) return false;
        panel_tick(p,now);
        if (p->ack==PENDING && id==(uint8_t)(p->next_key-1))
            p->ack=ok?ACCEPTED:REJECTED;
        return true;
    }
    if (*s=='L' && nf==3 && id<3) {
        size_t len=strlen(f[2]);
        if (len>2*MAX_LINE || len%2) return false;
        uint8_t row[MAX_LINE];
        for (size_t i=0;i<len;i+=2) {
            h=hex(f[2][i]); l=hex(f[2][i+1]);
            if (h<0 || l<0) return false;
            row[i/2]=(uint8_t)(16*h+l);
        }
        if (!utf8(row,len/2)) return false;
        memcpy(p->line[id],row,len/2);
        p->line[id][len/2]=0;
        return true;
    }
    return false;
}

bool panel_rx(panel_t *p,uint8_t byte,uint32_t now) {
    if (byte=='@') {
        if (p->receiving) p->bad++;
        p->receiving=true; p->used=0;
    } else if (p->receiving) {
        if (byte=='\n') {
            p->receiving=false;
            if (process(p,now)) { p->good++; return true; }
            p->bad++;
        } else if (byte<32 || byte>126 || p->used>=MAX_PAYLOAD+3) {
            p->receiving=false; p->bad++;
        } else p->rx[p->used++]=(char)byte;
    }
    return false;
}
