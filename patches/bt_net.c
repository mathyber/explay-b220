/* Internet over Bluetooth, built into the SD Apps loader (docs/apps/BT_NET_RU.md).
   Included by sd_app.c after its GO1 API functions.

   Settings -> Bluetooth gets the item "Интернет через ПК". Its window
   switches the Bluetooth internet on and off and picks the computer from
   the paired devices (or tries them all). While it is on, every GO1
   program's net_start/net_state/dns/tcp_* go over the firmware SPP client to
   "B220 Интернет" on the PC (tools/b220_internet.py), which opens the real
   connections; otherwise they use GPRS as before.

   Firmware pieces (docs/apps/BT_SPP_RU.md): SPP client wrapper 0x2474da activate(role),
   0x247530 register an event callback (the read and write wrappers need
   one), 0x2474f2 connect(address[6]), 0x247578 write (0 while the transmit
   FIFO is busy), 0x2475be Read_FIFO(n) (copies exactly n bytes), SPP_Disconnect
   0x5f3d90, Tx_Int_Enable 0x5f4152. spp_data 0x04383574: +0 link, +4 activated
   role, +0xc bytes still to transmit, +0x10/+0x14 receive FIFO write/read
   index, +0x18 callback, +0x38 maxMsgSize, FIFO of 5120 bytes at +0x60.
   * The receive FIFO overflows into an assert: every connection has a window
     of BT_WINDOW bytes that the proxy may send, given back with ACK frames.
   * The transmit path sends at most maxMsgSize per message and repeats the
     start of its buffer for longer writes: writes are at most maxMsgSize.
   * The FIFO is not emptied between links: drained before every HELLO.
   Paired devices: 0x6ae4c0(0xff) count, 0x6ae4d0(0xff, n from 1, info) with
   the UCS-2 name at +0 (20 characters) and the address at +0x52.

   Frames, both directions: u8 type, u8 id, u16 payload length (big-endian),
   payload. Phone -> PC: 01 HELLO "GO1BT" version window, 02 DNS id host,
   03 CONNECT id ipv4 port, 04 DATA id bytes, 05 CLOSE id, 06 ACK id u32
   (bytes of the connection the program has read so far, in total: a lost
   ACK is healed by the next one, repeated every second while waiting).
   PC -> phone: 81 HELLO "GO1BT" version, 82 DNS id ipv4 (0 = failed),
   83 CONNECTED id status (0 = ok), 84 DATA id bytes, 85 CLOSED id reason. */

#define BT_VERSION 2
#define BT_CONNS 4
#define BT_WINDOW 1024u     /* 4 windows + frame headers stay below the 5120-byte FIFO */
#define BT_MAX_DATA 512u
#define BT_TX 2048u        /* Opera loads classes into the same Static Byte Heap: keep BtNet small */
#define BT_IN (BT_MAX_DATA+4u)
#define BT_HOSTS 4
#define BT_HOST_MAX 63
#define BT_SPP ((volatile u32 *)0x04383574u)
#define BT_LINK (*(volatile u8 *)0x04383574u)
#define BT_FIFO_SIZE 5120u
#define BT_FIFO_BASE 0x043835d4u  /* spp_data+0x60 */
#define BT_CHUNKS 64
#define BT_TX_PENDING (BT_SPP[3])
#define BT_MAX_MSG (BT_SPP[0x38/4])
#define BT_CALLBACK (BT_SPP[6])
#define BT_MAGIC 0x42544e31u    /* 'BTN1': RAM block and settings file */
#define BT_NODE 0x15f001u       /* our item in the Bluetooth menu */
#define BT_MENU_CTRL 0x150027u  /* menu control of the Bluetooth window 0x150001 */
#define BT_WIN 0x160010u        /* our settings window */
#define BT_PAIRED 0xffu         /* paired-device list: every service */

typedef u32 (*BtF0)(void);
typedef u32 (*BtF1)(u32);
typedef u32 (*BtF2)(u32,u32);
typedef u32 (*BtF3)(u32,u32,u32);
typedef u32 (*BtInsert)(u32,u32,u32,const void *,u32);

enum { BT_OFF, BT_LINKING, BT_HELLO, BT_READY };
enum { BC_FREE, BC_OPEN, BC_CONNECTING, BC_CONNECTED, BC_PEER_CLOSED, BC_FAILED };

typedef struct { u32 state,id,head,count,unacked,up,down,taken,ack_time; u8 ring[BT_WINDOW]; } BtConn;
typedef struct { char host[BT_HOST_MAX+1]; u32 state,ip,id,since; } BtHost;  /* state 0 free, 1 asked, 2 answered */
typedef struct {
    u32 state,since,asked,connect_time,generation,dns_id;
    u32 tx_head,tx_count,tx_busy_since,tx_kicks,last_link,hellos,waiting,in_count,refused;
    u32 device;           /* automatic choice: paired device being tried, from 1 */
    volatile u32 chunk_head,chunk_lost;  /* written by bt_event in the Bluetooth task */
    volatile u32 link_answers,link_result;  /* connect confirmations and the last result */
    u32 link_logged;
    volatile u32 events,event_id,event_arg;  /* other firmware events, e.g. disconnect with its reason */
    u32 events_logged,rx_total,tx_total,writes,stats_time,stats_rx,stats_tx;
    char line[128],text[112];  /* log lines: kept off the stack, which is deep in a Java program */
    u32 chunk_tail,chunk_taken,mirror;   /* mirror: firmware write index after the last taken chunk */
    volatile u32 chunk_len[BT_CHUNKS];
    u8 address[6],pad[2]; /* the computer being connected */
    BtConn conns[BT_CONNS];
    BtHost hosts[BT_HOSTS];
    u8 tx[BT_TX];
    u8 in[BT_IN];
} BtNet;

/* Kept across programs in the RAM of the removed Sokoban (its undo boards,
   0x04388fa4..0x0438913c, after the 80-byte loader State); zero after boot. */
typedef struct {
    u32 magic,loaded;
    u32 enabled,automatic;    /* settings, also in E:\APPS\BTNET.CFG */
    u8 address[6],pad[2];
    u16 name[22];
    u32 net;                  /* BtNet from the Static Byte Heap, kept once allocated */
    u32 menu_pending;         /* the Bluetooth menu was opened: add our item */
    u32 selected,timer;       /* settings window */
} BtRam;
#define BT_SETTINGS_BYTES (4*4+8+44)  /* magic..name, as stored in the file */
_Static_assert(sizeof(BtRam)<=0x0438913cu-0x04388fa4u,"Must fit the free Sokoban RAM");
#define BR ((volatile BtRam *)0x04388fa4u)
#define NET ((BtNet *)BR->net)

static const u16 bt_cfg_path[]={'E',':','\\','A','P','P','S','\\','B','T','N','E','T','.','C','F','G',0};
static const u16 bt_apps_dir[]={'E',':','\\','A','P','P','S',0};
static const u16 bt_log_path[]={'E',':','\\','B','T','N','E','T','.','L','O','G',0};
static const u16 bt_old_path[]={'E',':','\\','B','T','N','E','T','.','O','L','D',0};

static void bt_zero(volatile void *to,u32 n) { volatile u8 *d=to; while (n--) *d++=0; }
static void bt_copy(volatile void *to,const volatile void *from,u32 n) {
    volatile u8 *d=to; const volatile u8 *s=from;
    while (n--) *d++=*s++;
}
static u32 bt_wlen(const u16 *s) { u32 n=0; while (s[n]) n++; return n; }

/* ---- settings ---- */

static void bt_ram(void) {
    if (BR->magic!=BT_MAGIC) {
        bt_zero(BR,sizeof(BtRam));
        BR->magic=BT_MAGIC;
        BR->automatic=1;
    }
    if (!BR->loaded) {
        BR->loaded=1;
        u8 file[BT_SETTINGS_BYTES];
        u32 h=api_open_wide(bt_cfg_path);
        if (!h) return;
        u32 n=api_read(h,file,sizeof(file));
        api_close(h);
        if (n==sizeof(file) && be32(file)==BT_MAGIC) {
            bt_copy(&BR->enabled,file+8,BT_SETTINGS_BYTES-8);
            BR->name[21]=0;
        }
    }
}

static void bt_save(void) {
    u8 file[BT_SETTINGS_BYTES];
    bt_copy(file,BR,BT_SETTINGS_BYTES);
    api_make_dir(bt_apps_dir);  /* fails harmlessly when it exists */
    u32 h=api_create(bt_cfg_path);
    if (h) { api_write(h,file,sizeof(file)); api_close(h); }
}

/* ---- E:\BTNET.LOG, one line per state change ---- */

static char *bt_put(char *p,const char *s) { while (*s) *p++=*s++; return p; }
static char *bt_num(char *p,u32 v) {
    char d[12]; u32 n=0;
    do { d[n++]=(char)('0'+v%10); v/=10; } while (v);
    while (n) *p++=d[--n];
    return p;
}
static char *bt_hex(char *p,u32 v) {
    for (int i=28;i>=0;i-=4) *p++="0123456789abcdef"[v>>i&15];
    return p;
}
static void bt_log2(const char *what,u32 value) {
    static const char *const names[]={"off","linking","hello","ready"};
    char *line=NET->line,*p=line;
    p=bt_num(p,api_ms()); p=bt_put(p," ");
    p=bt_put(p,names[NET->state&3]);
    p=bt_put(p," L"); p=bt_num(p,BT_LINK);
    p=bt_put(p," A"); p=bt_num(p,BT_SPP[1]);
    p=bt_put(p," tx"); p=bt_num(p,BT_TX_PENDING);
    p=bt_put(p," max"); p=bt_num(p,BT_MAX_MSG);
    p=bt_put(p," q"); p=bt_num(p,NET->tx_count);
    p=bt_put(p,": "); p=bt_put(p,what);
    if (value!=0xffffffffu) { p=bt_put(p," "); p=bt_num(p,value); }
    p=bt_put(p,"\r\n");
    u32 h=api_open_append(bt_log_path);
    if (!h) return;
    if (api_size(h)>200000) {
        /* Creating over the full log may fail, and logging then stopped for
           good: the full log becomes E:\BTNET.OLD and a new one starts. */
        api_close(h);
        api_remove(bt_old_path);
        api_rename(bt_log_path,bt_old_path);
        api_remove(bt_log_path);
        h=api_create(bt_log_path);
        if (!h) return;
    }
    api_write(h,line,(u32)(p-line));
    api_close(h);
}
#define bt_log(what) bt_log2(what,0xffffffffu)

/* ---- transmit ---- */

static u32 bt_tx_space(void) { return BT_TX-NET->tx_count; }
static void bt_tx_byte(u32 b) { BtNet *n=NET; n->tx[(n->tx_head+n->tx_count++)%BT_TX]=(u8)b; }
static u32 bt_frame(u32 type,u32 id,const void *a,u32 na) {
    const u8 *p=a;
    if (bt_tx_space()<4+na) return 0;
    bt_tx_byte(type); bt_tx_byte(id); bt_tx_byte(na>>8); bt_tx_byte(na);
    while (na--) bt_tx_byte(*p++);
    return 1;
}
static void bt_event(const u32 *event);  /* the data callback, below */

/* At most maxMsgSize per write, and only once the previous one left. */
static void bt_flush(void) {
    BtNet *n=NET;
    while (n->tx_count && BT_LINK) {
        u32 count=n->tx_count,linear=BT_TX-n->tx_head,max=BT_MAX_MSG;
        u32 chunk=max>=16 && max<=1024?max:64;
        if (count>linear) count=linear;
        if (count>chunk) count=chunk;
        if (BT_TX_PENDING) {
            u32 now=api_ms();
            if (!n->tx_busy_since) n->tx_busy_since=now;
            else if (now-n->tx_busy_since>1000) {
                bt_log2("transmit stuck, kick",BT_TX_PENDING);
                n->tx_busy_since=now;
                if (++n->tx_kicks<=20) FN(0x5f4153,BtF1)(1);
            }
            return;
        }
        n->tx_busy_since=0;
        if (!BT_CALLBACK) {  /* the wrappers refuse to work without it */
            bt_log("callback lost, registered again");
            FN(0x247531,BtF1)((u32)bt_event);
        }
        u32 sent=FN(0x247579,BtF2)((u32)(n->tx+n->tx_head),count);
        if (!sent || sent>count) {
            if (!n->refused) bt_log2("write refused",sent);
            n->refused=1;
            return;
        }
        n->refused=0;
        n->tx_total+=sent; n->writes++;
        n->tx_head=(n->tx_head+sent)%BT_TX;
        n->tx_count-=sent;
    }
}

/* ---- state ---- */

static void bt_reset(u32 state) {
    BtNet *n=NET;
    n->state=state;
    bt_log(state==BT_OFF?"reset: off":"reset: linking");
    n->since=api_ms();
    n->asked=n->waiting=0;
    n->tx_head=n->tx_count=n->in_count=0;
    for (u32 i=0;i<BT_CONNS;i++) if (n->conns[i].state!=BC_FREE) n->conns[i].state=BC_FAILED;
    for (u32 i=0;i<BT_HOSTS;i++) n->hosts[i].state=0;
}

/* The receive FIFO is not a byte ring. The firmware puts each received
   chunk at the write index, or at the start of the FIFO when it does not fit
   before the end (0x5f463c), and drops the tail; Read_FIFO also jumps to the
   start when the read would pass the end. So chunks are taken one by one, as
   the data callback reports them (bt_event), and the read index (+0x14) is
   moved past each chunk here. Everything not yet taken is dropped: */
static u32 bt_resync(void) {
    BtNet *n=NET;
    u32 w=BT_SPP[4],r=BT_SPP[5],dropped=n->chunk_head-n->chunk_tail;
    if (w<BT_FIFO_SIZE) { BT_SPP[5]=w; n->mirror=w; }
    n->chunk_tail=n->chunk_head;
    n->chunk_lost=0;
    n->chunk_taken=0;
    n->in_count=0;
    return dropped || w!=r;
}

static void bt_send_hello(void) {
    static const u8 hello[8]={'G','O','1','B','T',BT_VERSION,BT_WINDOW>>8,BT_WINDOW&255};
    BtNet *n=NET;
    n->tx_head=n->tx_count=0;
    if (bt_resync()) bt_log("old data dropped");
    bt_frame(1,0,hello,sizeof(hello));
    n->state=BT_HELLO;
    n->since=api_ms();
    bt_log2("hello sent",++n->hellos);
    bt_flush();
}

static BtConn *bt_find(u32 id) {
    BtNet *n=NET;
    for (u32 i=0;i<BT_CONNS;i++) if (n->conns[i].state!=BC_FREE && n->conns[i].id==id) return &n->conns[i];
    return 0;
}

static void bt_frame_in(u32 type,u32 id,const u8 *p,u32 len) {
    BtNet *n=NET;
    BtConn *c=bt_find(id);
    n->waiting=0;  /* any frame: the PC program is alive */
    if (type==0x82) {
        for (u32 i=0;i<BT_HOSTS;i++)
            if (n->hosts[i].state==1 && n->hosts[i].id==id && len>=4) {
                n->hosts[i].ip=be32(p);
                n->hosts[i].state=2;
                n->hosts[i].since=api_ms();
            }
    } else if (type==0x83 && c && c->state==BC_CONNECTING) {
        c->state=len && !p[0]?BC_CONNECTED:BC_FAILED;
        bt_log2(c->state==BC_CONNECTED?"connected":"connect failed",id);
    } else if (type==0x84 && c) {
        if (c->count+len>BT_WINDOW) { c->state=BC_FAILED; return; }  /* the proxy broke the window */
        for (u32 i=0;i<len;i++) c->ring[(c->head+c->count+i)%BT_WINDOW]=p[i];
        c->count+=len;
        c->down+=len;
    } else if (type==0x85 && c && (c->state==BC_CONNECTED || c->state==BC_CONNECTING)) {
        c->state=c->state==BC_CONNECTED && len && !p[0]?BC_PEER_CLOSED:BC_FAILED;
        bt_log2(c->state==BC_PEER_CLOSED?"server closed, bytes down":"connection error, bytes down",c->down);
    }
}

/* Handles whole frames in n->in; 0 when the session had to start again. */
static u32 bt_parse(void) {
    BtNet *n=NET;
    if (n->state==BT_HELLO) {
        /* Only the exact answer counts; anything before it is dropped. */
        static const u8 answer[10]={0x81,0,0,6,'G','O','1','B','T',BT_VERSION};
        u32 i,k;
        for (i=0;i+sizeof(answer)<=n->in_count;i++) {
            for (k=0;k<sizeof(answer) && n->in[i+k]==answer[k];k++) {}
            if (k==sizeof(answer)) break;
        }
        if (i+sizeof(answer)<=n->in_count) {
            i+=sizeof(answer);
            n->state=BT_READY;
            bt_log("proxy answered: ready");
        } else if (n->in_count>=sizeof(answer)) i=n->in_count-(sizeof(answer)-1);
        else i=0;
        bt_copy(n->in,n->in+i,n->in_count-i);
        n->in_count-=i;
    }
    if (n->state==BT_READY) {
        u32 at=0;
        while (n->in_count-at>=4) {
            u32 length=(u32)n->in[at+2]<<8|n->in[at+3];
            if (length>BT_MAX_DATA) {  /* lost the framing: start the session again */
                bt_log2("bad frame, length",length);
                bt_reset(BT_LINKING);
                return 0;
            }
            if (n->in_count-at<4+length) break;
            bt_frame_in(n->in[at],n->in[at+1],n->in+at+4,length);
            n->hellos=0;
            at+=4+length;
        }
        bt_copy(n->in,n->in+at,n->in_count-at);
        n->in_count-=at;
    }
    return 1;
}

static void bt_receive(void) {
    BtNet *n=NET;
    for (;;) {
        if (n->chunk_lost) {  /* the callback ring overflowed */
            bt_log("received data lost");
            bt_resync();
            if (n->state==BT_READY) bt_reset(BT_LINKING);
            return;
        }
        if (n->chunk_tail==n->chunk_head) return;
        u32 len=n->chunk_len[n->chunk_tail%BT_CHUNKS];
        /* Where the firmware put it: after the last chunk, or at the start. */
        u32 pos=n->mirror+len<BT_FIFO_SIZE?n->mirror:0,ptr=BT_FIFO_BASE+pos;
        if (!len || len>=BT_FIFO_SIZE) {
            bt_log2("bad chunk length",len);
            bt_resync();
            if (n->state==BT_READY) bt_reset(BT_LINKING);
            return;
        }
        u32 room=BT_IN-n->in_count,count=len-n->chunk_taken;
        if (!room) return;  /* bt_parse found no whole frame in a full buffer: cannot happen */
        if (count>room) count=room;
        bt_copy(n->in+n->in_count,(const u8 *)(ptr+n->chunk_taken),count);
        n->in_count+=count;
        n->rx_total+=count;
        n->chunk_taken+=count;
        if (n->chunk_taken==len) {
            n->chunk_taken=0;
            n->chunk_tail++;
            n->mirror=pos+len;
            BT_SPP[5]=pos+len;  /* the firmware may now reuse this space */
        }
        if (!bt_parse()) return;
    }
}

/* The computer to connect to: the chosen one, or the next paired device. */
static u32 bt_pick(void) {
    BtNet *n=NET;
    if (!BR->automatic) { bt_copy(n->address,BR->address,6); return 1; }
    u32 count=FN(0x6ae4c1,BtF1)(BT_PAIRED)&0xffff;
    if (!count) return 0;
    u8 info[0x5c];
    for (u32 tries=0;tries<count;tries++) {
        n->device=n->device%count+1;
        if (!FN(0x6ae4d1,BtF3)(BT_PAIRED,n->device,(u32)info)) {
            bt_copy(n->address,info+0x52,6);
            return 1;
        }
    }
    return 0;
}

/* ACK: everything read so far. Repeated by bt_pump while the connection waits. */
static void bt_ack(BtConn *c) {
    if (NET->state!=BT_READY) return;
    u8 a[4]={(u8)(c->taken>>24),(u8)(c->taken>>16),(u8)(c->taken>>8),(u8)c->taken};
    if (bt_frame(6,c->id,a,4)) { c->unacked=0; c->ack_time=api_ms(); bt_flush(); }
}

/* Every 10 s while linked, when something moved: bytes both ways, FIFO
   indexes, and per connection bytes down / waiting in the ring / read. */
static void bt_stats(u32 now) {
    BtNet *n=NET;
    if (now-n->stats_time<10000) return;
    n->stats_time=now;
    char *line=n->text,*p=line;
    p=bt_put(p,"rx "); p=bt_num(p,n->rx_total);
    p=bt_put(p," tx "); p=bt_num(p,n->tx_total);
    p=bt_put(p," w "); p=bt_num(p,n->writes);
    p=bt_put(p," fifo "); p=bt_num(p,BT_SPP[4]); p=bt_put(p,"/"); p=bt_num(p,BT_SPP[5]);
    p=bt_put(p," f "); p=bt_hex(p,BT_SPP[7]);
    for (u32 i=0;i<BT_CONNS;i++) {
        BtConn *c=&n->conns[i];
        if (c->state==BC_FREE || p-line>80) continue;
        p=bt_put(p," #"); p=bt_num(p,c->id); p=bt_put(p,":"); p=bt_num(p,c->down);
        p=bt_put(p,"/"); p=bt_num(p,c->count); p=bt_put(p,"/"); p=bt_num(p,c->taken);
    }
    *p=0;
    if (n->rx_total==n->stats_rx && n->tx_total==n->stats_tx) return;  /* quiet: nothing new */
    n->stats_rx=n->rx_total; n->stats_tx=n->tx_total;
    bt_log(line);
}

static void bt_pump(void) {
    BtNet *n=NET;
    u32 now=api_ms();
    if (!n || n->state==BT_OFF) return;
    if (BT_LINK!=n->last_link) { n->last_link=BT_LINK; bt_log(n->last_link?"link up":"link down"); }
    if (n->link_answers!=n->link_logged) { n->link_logged=n->link_answers; bt_log2("link answer",n->link_result); }
    if (n->events!=n->events_logged) {
        n->events_logged=n->events;
        char *line=n->text,*p=bt_put(line,"event ");
        p=bt_hex(p,n->event_id); p=bt_put(p," "); p=bt_hex(p,n->event_arg); *p=0;
        bt_log(line);
    }
    if (!BT_LINK) {
        if (n->state!=BT_LINKING) { bt_reset(BT_OFF); return; }  /* link lost */
        if (now-n->since>60000) { bt_log("no link for 60 s"); n->state=BT_OFF; return; }
        if (!BT_SPP[1]) {  /* SPP not activated yet (it usually is after boot) */
            if (!(n->asked&1)) { n->asked|=1; bt_log("activate"); FN(0x2474db,BtF1)(2); }
        } else if (!(n->asked&2) || now-n->connect_time>10000) {
            /* Retried every 10 s; the automatic choice moves to the next device. */
            n->asked|=2; n->connect_time=now;
            if (bt_pick()) { bt_log2("connect, device",n->device); FN(0x2474f3,BtF2)((u32)n->address,0); }
        }
        return;
    }
    if (n->state==BT_LINKING && n->hellos>=3) {
        bt_log("three bad starts, disconnect");
        n->hellos=0;
        FN(0x5f3d91,BtF0)();
        bt_reset(BT_LINKING);
        return;
    }
    if (n->state==BT_LINKING) bt_send_hello();
    else if (n->state==BT_HELLO && now-n->since>(n->hellos==1?2000u:n->hellos==2?4000u:8000u)) {
        /* The first HELLO after the link comes up is often lost: 2, 4, 8 s. */
        if (n->hellos>=4) {
            bt_log("no answer to hello, disconnect");  /* a phone or headset, not the PC program */
            n->hellos=0;
            FN(0x5f3d91,BtF0)();
            bt_reset(BT_LINKING);
            return;
        }
        bt_send_hello();
    }
    bt_flush();
    bt_receive();
    if (n->state==BT_READY) {
        for (u32 i=0;i<BT_CONNS;i++) {
            BtConn *c=&n->conns[i];
            if (c->state==BC_CONNECTED && c->count<BT_WINDOW/2 && now-c->ack_time>1000) bt_ack(c);
        }
        bt_stats(now);
    }
    bt_flush();
    /* A TCP connect to a dead server takes the PC up to ~21 s to fail. */
    if (n->state==BT_READY && n->waiting && api_ms()-n->waiting>30000) {
        bt_log("proxy silent for 30 s, hello again");
        bt_reset(BT_LINKING);
        n->hellos=0;
    }
}

/* The SPP read and write wrappers work only while an event callback is
   registered; the firmware calls it from its Bluetooth handlers. It stays
   registered: this code is in ROM and outlives every program. */
static void bt_event(const u32 *event) {
    /* Data indication (SPP_handleDataInd 0x5f4e32): {0x100c0002, status byte,
       length, FIFO base}, sent after the chunk went into the FIFO (status 0)
       or was dropped for lack of room (status 1). It runs in the Bluetooth
       task: only the ring is touched here. */
    BtNet *n=NET;
    if (!n) return;
    /* Connect confirmation (0x5f46b0): result byte, 0 = linked. A refused
       link (lost pairing key, no SPP service) shows here in the log. */
    if (event[0]==0x100c0004u) { n->link_result=event[1]>>24; n->link_answers++; return; }
    if (event[0]!=0x100c0002u) {
        /* Logged by bt_pump: 0x100c0005 is the disconnect, its first byte the
           reason. 0x100c0003 comes after every write: not logged (a log line
           takes ~30 ms on the phone). */
        if (event[0]==0x100c0003u) return;
        n->event_id=event[0]; n->event_arg=event[1]; n->events++;
        return;
    }
    u32 head=n->chunk_head;
    if (event[1]>>24 || head-n->chunk_tail>=BT_CHUNKS) { n->chunk_lost=1; return; }
    n->chunk_len[head%BT_CHUNKS]=event[2];
    n->chunk_head=head+1;
}

/* ---- GO1 API over Bluetooth ---- */

static u32 bt_net_state(void) {
    bt_pump();
    u32 s=NET?NET->state:BT_OFF;
    return s==BT_READY?GO1_NET_READY:s==BT_OFF?GO1_NET_OFF:GO1_NET_CONNECTING;
}

static u32 bt_net_start(void) {
    if (!BR->net) {
        void *block=api_alloc_static(sizeof(BtNet));
        if (!block) return GO1_NET_OFF;
        bt_zero(block,sizeof(BtNet));
        BR->net=(u32)block;
    }
    if (NET->state==BT_OFF) {
        if (!BT_CALLBACK) FN(0x247531,BtF1)((u32)bt_event);
        NET->hellos=NET->tx_kicks=0;
        bt_reset(BT_LINKING);
    }
    return bt_net_state();
}

static u32 bt_dns(const char *host) {
    BtNet *n=NET;
    u32 len=0,now;
    bt_pump();
    if (!n || n->state!=BT_READY) return 0;
    while (host[len]) len++;
    if (!len || len>BT_HOST_MAX) return 0;
    now=api_ms();
    BtHost *free_slot=0,*oldest=&n->hosts[0];
    for (u32 i=0;i<BT_HOSTS;i++) {
        BtHost *h=&n->hosts[i];
        u32 k=0;
        if (!h->state) { if (!free_slot) free_slot=h; continue; }
        while (k<=len && h->host[k]==host[k]) k++;
        if (k>len) {
            if (h->state==1) { if (now-h->since>10000) h->state=0; return 0; }
            if (!h->ip && now-h->since>5000) h->state=0;  /* not found: ask again later */
            return h->ip;
        }
        if (now-h->since>now-oldest->since) oldest=h;
    }
    BtHost *h=free_slot?free_slot:oldest;
    n->dns_id=n->dns_id%255+1;
    if (!bt_frame(2,n->dns_id,host,len)) return 0;
    bt_copy(h->host,host,len+1);
    h->state=1; h->id=n->dns_id; h->ip=0; h->since=now;
    if (!n->waiting) n->waiting=now;
    bt_log2("dns asked, name length",len);
    bt_flush();
    return 0;
}

/* Handles are 0x100|id; the id carries a generation so that late frames of a
   closed connection never reach a new one in the same slot. */
static BtConn *bt_conn(u32 handle) { return NET && handle>>8==1?bt_find(handle&255):0; }

static u32 bt_tcp_open(void) {
    BtNet *n=NET;
    bt_pump();
    if (!n || n->state!=BT_READY) return 0;
    for (u32 i=0;i<BT_CONNS;i++) {
        BtConn *c=&n->conns[i];
        if (c->state!=BC_FREE) continue;
        n->generation=n->generation%63+1;
        c->id=n->generation<<2|i;
        c->state=BC_OPEN; c->head=c->count=c->unacked=c->up=c->down=c->taken=c->ack_time=0;
        return 0x100|c->id;
    }
    return 0;
}

static u32 bt_tcp_connect(u32 handle,u32 ipv4,u32 port) {
    BtConn *c=bt_conn(handle);
    bt_pump();
    if (!c || NET->state!=BT_READY) return GO1_ERROR;
    if (c->state==BC_OPEN) {
        u8 a[6]={(u8)(ipv4>>24),(u8)(ipv4>>16),(u8)(ipv4>>8),(u8)ipv4,(u8)(port>>8),(u8)port};
        if (!bt_frame(3,c->id,a,6)) return GO1_AGAIN;
        c->state=BC_CONNECTING;
        if (!NET->waiting) NET->waiting=api_ms();
        bt_log2("tcp connect, port",port);
        bt_flush();
        return GO1_AGAIN;
    }
    return c->state==BC_CONNECTING?GO1_AGAIN:c->state==BC_CONNECTED?0:GO1_ERROR;
}

static u32 bt_tcp_send(u32 handle,const void *data,u32 length) {
    BtConn *c=bt_conn(handle);
    bt_pump();
    if (!c || NET->state!=BT_READY || c->state!=BC_CONNECTED) return GO1_ERROR;
    if (!length) return 0;
    if (length>BT_MAX_DATA) length=BT_MAX_DATA;
    if (bt_tx_space()<5) { bt_flush(); return GO1_AGAIN; }
    if (bt_tx_space()<4+length) length=bt_tx_space()-4;
    bt_frame(4,c->id,data,length);
    c->up+=length;
    bt_flush();
    return length;
}

static u32 bt_tcp_recv(u32 handle,void *buffer,u32 length) {
    BtConn *c=bt_conn(handle);
    u8 *out=buffer;
    u32 got=0;
    bt_pump();
    if (!c) return GO1_ERROR;
    while (got<length && c->count) {
        out[got++]=c->ring[c->head];
        c->head=(c->head+1)%BT_WINDOW;
        c->count--;
    }
    c->unacked+=got;
    c->taken+=got;
    /* The window goes back in halves, or at once when the ring is empty. */
    if (c->unacked && (c->unacked>=BT_WINDOW/2 || !c->count)) bt_ack(c);
    if (got) return got;
    if (!length) return 0;
    return c->state==BC_PEER_CLOSED?0:c->state==BC_FAILED || NET->state!=BT_READY?GO1_ERROR:GO1_AGAIN;
}

static void bt_tcp_close(u32 handle) {
    BtConn *c=bt_conn(handle);
    if (!c) return;
    if (NET->state==BT_READY) { bt_frame(5,c->id,0,0); bt_flush(); }
    bt_log2("tcp close, bytes up",c->up);
    bt_log2("tcp close, bytes down",c->down);
    c->state=BC_FREE;
}

/* A program ended: its connections go; the Bluetooth link stays for the next one. */
static void bt_app_closed(void) {
    if (BR->magic!=BT_MAGIC || !BR->net) return;
    for (u32 i=0;i<BT_CONNS;i++)
        if (NET->conns[i].state!=BC_FREE) bt_tcp_close(0x100|NET->conns[i].id);
}

/* Switched off in the settings: connections fail, the link is dropped. */
static void bt_net_off(void) {
    if (!BR->net) return;
    bt_app_closed();
    if (NET->state!=BT_OFF) { bt_reset(BT_OFF); if (BT_LINK) FN(0x5f3d91,BtF0)(); }
}

/* The GO1 API network: Bluetooth when switched on, else GPRS. */
static u32 bt_on(void) { bt_ram(); return BR->enabled; }
static u32 go_net_start(void) { return bt_on()?bt_net_start():api_net_start(); }
static u32 go_net_state(void) { return bt_on()?bt_net_state():api_net_state(); }
static u32 go_dns(const char *host) { return bt_on()?bt_dns(host):api_dns(host); }
static u32 go_tcp_open(void) { return bt_on()?bt_tcp_open():api_tcp_open(); }
static u32 go_tcp_connect(u32 h,u32 ip,u32 port) { return bt_on()?bt_tcp_connect(h,ip,port):api_tcp_connect(h,ip,port); }
static u32 go_tcp_send(u32 h,const void *d,u32 n) { return bt_on()?bt_tcp_send(h,d,n):api_tcp_send(h,d,n); }
static u32 go_tcp_recv(u32 h,void *b,u32 n) { return bt_on()?bt_tcp_recv(h,b,n):api_tcp_recv(h,b,n); }
static void go_tcp_close(u32 h) { if (bt_on()) bt_tcp_close(h); else api_tcp_close(h); }

/* ---- Settings -> Bluetooth: the item and its window ---- */

#define BT_TEXT(s) ((const u16 *)(s))
static const u16 *const bt_item_label=BT_TEXT(u"Интернет через ПК");

typedef u32 (*CloseWin)(u32);
static void bt_settings_draw(void);

/* The firmware builds the Bluetooth menu (0x5a0c14) right after its window
   opens: 4 items, 5 while Bluetooth is on. Ours goes after them. */
static void bt_menu_add(void) {
    struct {const u16 *s;u16 length,padding;} label={bt_item_label,(u16)bt_wlen(bt_item_label),0};
    u32 item[6]={(u32)&label,0,0,0,0,0};
    u32 index=4+(FN(0x59f4ff,BtF0)()?1:0);
    FN(0x6aba99,BtInsert)(index,BT_NODE,0,item,BT_MENU_CTRL);
}

/* Window description: handler, id, soft keys (select, -, back), end. */
u32 bt_settings_handler(u32 win,u32 msg,u32 param);
static const u32 bt_settings_window[]={0xf002,(u32)bt_settings_handler,0xf003,BT_WIN,
                                       0xf01d,0x40000013,0x40000001,0x40000014,0xf021};
static void bt_settings_open(void) { FN(0x4d7da3,Create)((u32)bt_settings_window,0); }

/* Replaces the handler of the Bluetooth window 0x150001 (0x5a13cb). */
__attribute__((used,section(".entry")))
u32 bt_menu_handler(u32 win,u32 msg,u32 param) {
    Handler original=FN(0x5a13cb,Handler);
    if (msg==0xf021) { u32 r=original(win,msg,param); bt_ram(); BR->menu_pending=1; return r; }
    if (BR->magic==BT_MAGIC && BR->menu_pending) { BR->menu_pending=0; bt_menu_add(); }
    /* The same messages the firmware takes as "select" (OK, left soft key, ...). */
    if ((msg==0xf03a || msg==0xf03c || msg==0xf03d || msg==0xfa16 || msg==0xfa1b) &&
        FN(0x6abaa9,BtF1)(BT_MENU_CTRL)==BT_NODE) {
        bt_settings_open();
        return 1;
    }
    return original(win,msg,param);
}

#define BT_ROWS 3
/* "Label: value" on one line (the text call has no right alignment here). */
static void bt_row(u32 row,const u16 *label,const volatile u16 *value) {
    u32 y=30+row*26,selected=BR->selected==row,n=0;
    u16 line[40];
    while (label[n] && n<38) { line[n]=label[n]; n++; }
    if (value) {
        line[n++]=':'; line[n++]=' ';
        for (u32 k=0;value[k] && n<39;k++) line[n++]=value[k];
    }
    if (selected) fill(0,y,176,22,0x2104);
    text_wide_at(4,y+3,line,n,selected?0x07ff:0xffff,TEXT_LEFT);
}

static const u16 *bt_status(void) {
    if (!BR->enabled) return BT_TEXT(u"Сейчас через GPRS");
    if (!FN(0x59f4ff,BtF0)()) return BT_TEXT(u"Включите Bluetooth");
    if (!BR->automatic && !BR->address[0] && !BR->address[1] && !BR->address[2] && !BR->address[3])
        return BT_TEXT(u"Выберите компьютер");
    if (BR->automatic && !(FN(0x6ae4c1,BtF1)(BT_PAIRED)&0xffff)) return BT_TEXT(u"Сопрягите телефон с ПК");
    u32 s=BR->net?NET->state:BT_OFF;
    if (s==BT_READY) return BT_TEXT(u"Подключено к ПК");
    if (s==BT_HELLO) return BT_TEXT(u"Ждём программу на ПК");
    if (s==BT_LINKING) return BT_TEXT(u"Подключение…");
    return BT_TEXT(u"Подключится само");
}

static void bt_settings_draw(void) {
    clear_panel();
    text_wide_at(0,4,bt_item_label,bt_wlen(bt_item_label),0xffff,8);
    bt_row(0,BT_TEXT(u"Интернет"),BR->enabled?BT_TEXT(u"Вкл."):BT_TEXT(u"Выкл."));
    u16 name[23];
    if (BR->automatic) bt_copy(name,BT_TEXT(u"Любой"),12);
    else { bt_copy(name,BR->name,44); name[21]=0; }
    bt_row(1,BT_TEXT(u"ПК"),name);
    bt_row(2,BT_TEXT(u"Проверить связь"),0);
    const u16 *status=bt_status();
    text_wide_at(0,110,status,bt_wlen(status),0x07e0,8);
    static const u16 *const hint1=BT_TEXT(u"На ПК нужна программа");
    static const u16 *const hint2=BT_TEXT(u"«B220 Интернет»");
    text_wide_at(0,136,hint1,bt_wlen(hint1),0x8410,8);
    text_wide_at(0,154,hint2,bt_wlen(hint2),0x8410,8);
}

/* OK on "ПК": Любой -> each paired device -> Любой. */
static void bt_next_computer(void) {
    u32 count=FN(0x6ae4c1,BtF1)(BT_PAIRED)&0xffff,next=0;
    if (!BR->automatic) {
        u8 info[0x5c];
        for (u32 i=1;i<=count;i++)
            if (!FN(0x6ae4d1,BtF3)(BT_PAIRED,i,(u32)info)) {
                u32 same=1;
                for (u32 k=0;k<6;k++) if (info[0x52+k]!=BR->address[k]) same=0;
                if (same) { next=i+1; break; }
            }
        if (!next) next=count+1;
    } else next=1;
    u8 info[0x5c];
    if (next<=count && !FN(0x6ae4d1,BtF3)(BT_PAIRED,next,(u32)info)) {
        BR->automatic=0;
        bt_copy(BR->address,info+0x52,6);
        bt_zero(BR->name,sizeof(BR->name));
        bt_copy(BR->name,info,40);
    } else BR->automatic=1;
    bt_save();
    bt_net_off();  /* reconnect to the new choice when a program asks */
}

static void bt_settings_key(u32 msg) {
    if (msg==0xfa01) BR->selected=(BR->selected+BT_ROWS-1)%BT_ROWS;
    else if (msg==0xfa02) BR->selected=(BR->selected+1)%BT_ROWS;
    else if (BR->selected==0) { BR->enabled=!BR->enabled; bt_save(); if (!BR->enabled) bt_net_off(); }
    else if (BR->selected==1) bt_next_computer();
    else if (BR->enabled) bt_net_start();
    bt_settings_draw();
}

__attribute__((used,section(".entry")))
u32 bt_settings_handler(u32 win,u32 msg,u32 param) {
    if (msg==0xf021) {
        bt_ram();
        BR->selected=0;
        BR->timer=FN(0x1f55ef,CreateTimer)(win,1000,1)&255;  /* status refresh */
        return 1;
    }
    if (msg==0xf022) { if (BR->timer) FN(0x1f5641,StopTimer)(BR->timer); BR->timer=0; return 1; }
    if (msg==0xf024 || msg==0xf025) { bt_settings_draw(); return 1; }
    if (msg==MSG_TIMER && param && *(const u8 *)param==BR->timer) {
        if (BR->enabled && BR->net) bt_pump();
        bt_settings_draw();
        return 1;
    }
    if (msg==0xfa01 || msg==0xfa02 || msg==0xfa1b || msg==0xfa16) { bt_settings_key(msg); return 1; }
    if (msg==0xfa17) { FN(0x6a5b99,CloseWin)(win); return 1; }
    return 0;
}


/* Found by tools/build_sd_app.py, which points the Bluetooth window
   description (0x6e42dc, f002 handler) at bt_menu_handler. */
__attribute__((used,retain))
const u32 bt_hooks[]={0x4254484bu /* 'BTHK' */,(u32)bt_menu_handler};
