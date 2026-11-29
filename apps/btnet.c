/* Internet over Bluetooth for GO1N programs (BT_NET_RU.md).

   Include this file once ("#include "../apps/btnet.c"") and wrap the API:
       api = btnet_api(program_api);   on every go1_main call
       btnet_close();                  on GO1_CLOSE (mandatory)
   When E:\BTNET.TXT holds a Bluetooth address ("AA:BB:CC:DD:EE:FF" of the PC
   or phone that shares its connection), net_start/net_state/dns/tcp_* go over
   the firmware SPP client to tools/bt_proxy.py, which opens the real TCP
   connections. Without the file the API is returned unchanged (GPRS).

   Firmware SPP (BT_SPP_RU.md): wrapper 0x2474da activate(role),
   0x247530 register callback, 0x247556 release it, 0x2474f2 connect(addr),
   0x247578 write (0 while the TX FIFO is busy), 0x2475be Read_FIFO(n), which
   copies exactly n bytes; spp_data 0x04383574: +0 link, +4 activated role,
   +0x10/+0x14 receive FIFO write/read indexes, FIFO of 5120 bytes at +0x60,
   +0xc bytes still to transmit, +0x38 maxMsgSize. The firmware transmit path
   (uart_callback 0x5f4480) sends at most maxMsgSize per message and, for a
   longer write, sends the start of its buffer again instead of the rest, so
   every write here is at most maxMsgSize long.
   The firmware asserts when the FIFO overflows, so the proxy may only send
   what the phone allowed: every connection has a window of BT_WINDOW bytes,
   given back with ACK frames as the program reads.

   Frames, both directions: u8 type, u8 id, u16 payload length (big-endian),
   payload. Phone -> proxy: 01 HELLO "GO1BT" version window, 02 DNS id host,
   03 CONNECT id ipv4 port, 04 DATA id bytes, 05 CLOSE id, 06 ACK id u16.
   Proxy -> phone: 81 HELLO "GO1BT" version, 82 DNS id ipv4 (0 = failed),
   83 CONNECTED id status (0 = ok), 84 DATA id bytes, 85 CLOSED id reason. */
#include "go1.h"

#define BT_VERSION 1
#define BT_CONNS 4
#define BT_WINDOW 1024u      /* 4 windows + frame headers stay below the 5120-byte FIFO */
#define BT_MAX_DATA 512u     /* largest DATA payload in either direction */
#define BT_TX 4096u
#define BT_IN (BT_MAX_DATA+4u)
#define BT_HOSTS 4
#define BT_HOST_MAX 63

#define BT_SPP ((volatile go1_u32 *)0x04383574u)
#define BT_LINK (*(volatile unsigned char *)0x04383574u)
#define BT_FIFO_SIZE 5120u
#define BT_TX_PENDING (BT_SPP[3])     /* +0xc */
#define BT_MAX_MSG (BT_SPP[0x38/4])   /* +0x38 */

typedef go1_u32 (*BtFn0)(void);
typedef go1_u32 (*BtFn1)(go1_u32);
typedef go1_u32 (*BtFn2)(go1_u32, go1_u32);
#define BT_CALL0(a) (((BtFn0)((a)|1u))())
#define BT_CALL1(a, x) (((BtFn1)((a)|1u))((go1_u32)(x)))
#define BT_CALL2(a, x, y) (((BtFn2)((a)|1u))((go1_u32)(x), (go1_u32)(y)))

enum { BT_OFF, BT_LINKING, BT_HELLO, BT_READY };
enum { BC_FREE, BC_OPEN, BC_CONNECTING, BC_CONNECTED, BC_PEER_CLOSED, BC_FAILED };

typedef struct {
    go1_u32 state, id, head, count, unacked;
    unsigned char ring[BT_WINDOW];
} BtConn;

typedef struct {
    char host[BT_HOST_MAX+1];
    go1_u32 state, ip, id, since;  /* state 0 free, 1 asked, 2 answered */
} BtHost;

static const Go1Api *bt_base;
static Go1Api bt_wrapped;
static go1_u32 bt_enabled, bt_checked, bt_state, bt_since, bt_asked, bt_connect_time, bt_callback, bt_generation, bt_dns_id;
static unsigned char bt_address[6];
static BtConn bt_conns[BT_CONNS];
static BtHost bt_hosts[BT_HOSTS];
static unsigned char bt_tx[BT_TX];
static go1_u32 bt_tx_head, bt_tx_count, bt_tx_busy_since, bt_tx_kicks, bt_last_link, bt_hellos;
static go1_u32 bt_waiting;  /* ms when a DNS or CONNECT went out unanswered, 0 = none */
static unsigned char bt_in[BT_IN];
static go1_u32 bt_in_count;

/* The SPP message handlers call this, probably from the Bluetooth task. The
   wrappers only need one to be registered; the program polls the FIFO. */
static void bt_event(const go1_u32 *event) { (void)event; }

/* Byte copies through volatile, so that clang does not emit memcpy calls. */
static void bt_copy(void *to, const void *from, go1_u32 n) {
    volatile unsigned char *d = to;
    const unsigned char *s = from;
    while (n--) *d++ = *s++;
}

/* E:\BTNET.LOG: one line per state change, for reports from the phone. */
static char *bt_put(char *p, const char *s) { while (*s) *p++ = *s++; return p; }
static char *bt_num(char *p, go1_u32 v) {
    char d[12]; go1_u32 n = 0;
    do { d[n++] = (char)('0'+v%10); v /= 10; } while (v);
    while (n) *p++ = d[--n];
    return p;
}
static void bt_log2(const char *what, go1_u32 value) {
    static const unsigned short path[] = {'E',':','\\','B','T','N','E','T','.','L','O','G',0};
    static const char *names[] = {"off", "linking", "hello", "ready"};
    char line[160], *p = line;
    go1_u32 h;
    p = bt_num(p, bt_base->ms()); p = bt_put(p, " ");
    p = bt_put(p, names[bt_state & 3]);
    p = bt_put(p, " L"); p = bt_num(p, BT_LINK);
    p = bt_put(p, " A"); p = bt_num(p, BT_SPP[1]);
    p = bt_put(p, " S"); p = bt_num(p, BT_SPP[0x54/4]);
    p = bt_put(p, " tx"); p = bt_num(p, BT_TX_PENDING);
    p = bt_put(p, " max"); p = bt_num(p, BT_MAX_MSG);
    p = bt_put(p, " q"); p = bt_num(p, bt_tx_count);
    p = bt_put(p, ": "); p = bt_put(p, what);
    if (value != 0xffffffffu) { p = bt_put(p, " "); p = bt_num(p, value); }
    p = bt_put(p, "\r\n");
    h = bt_base->open_append(path);
    if (!h) return;
    if (bt_base->file_size(h) > 200000) { bt_base->close(h); h = bt_base->create(path); if (!h) return; }
    bt_base->write(h, line, (go1_u32)(p - line));
    bt_base->close(h);
}
#define bt_log(what) bt_log2(what, 0xffffffffu)

static go1_u32 bt_hex(char c) {
    if (c >= '0' && c <= '9') return (go1_u32)(c-'0');
    if (c >= 'a' && c <= 'f') return (go1_u32)(c-'a'+10);
    if (c >= 'A' && c <= 'F') return (go1_u32)(c-'A'+10);
    return 16;
}

/* "AA:BB:CC:DD:EE:FF" -> bt_address[0] = FF (least significant first). */
static go1_u32 bt_load_address(void) {
    static const unsigned short path[] = {'E',':','\\','B','T','N','E','T','.','T','X','T',0};
    char text[64];
    go1_u32 h = bt_base->open_wide(path), n, count = 0, i = 0;
    if (!h) return 0;
    n = bt_base->read(h, text, sizeof(text)-1);
    bt_base->close(h);
    if (n == GO1_ERROR) return 0;
    text[n] = 0;
    while (text[i] && count < 6) {
        go1_u32 hi = bt_hex(text[i]);
        if (hi < 16) {
            go1_u32 lo = bt_hex(text[i+1]);
            if (lo >= 16) return 0;
            bt_address[5-count++] = (unsigned char)(hi*16+lo);
            i += 2;
        } else i++;
    }
    return count == 6;
}

/* ---- transmit queue ---- */

static go1_u32 bt_tx_space(void) { return BT_TX - bt_tx_count; }

static void bt_tx_byte(go1_u32 b) {
    bt_tx[(bt_tx_head + bt_tx_count++) % BT_TX] = (unsigned char)b;
}

/* Queues one frame; 0 when it does not fit. */
static go1_u32 bt_frame(go1_u32 type, go1_u32 id, const void *a, go1_u32 na, const void *b, go1_u32 nb) {
    const unsigned char *p;
    if (bt_tx_space() < 4+na+nb) return 0;
    bt_tx_byte(type); bt_tx_byte(id); bt_tx_byte((na+nb) >> 8); bt_tx_byte(na+nb);
    for (p = a; na--; ) bt_tx_byte(*p++);
    for (p = b; nb--; ) bt_tx_byte(*p++);
    return 1;
}

/* Largest write the firmware sends in one message. */
static go1_u32 bt_chunk(void) {
    go1_u32 max = BT_MAX_MSG;
    return max >= 16 && max <= 1024 ? max : 64;
}

static void bt_flush(void) {
    while (bt_tx_count && BT_LINK) {
        go1_u32 n = bt_tx_count, linear = BT_TX - bt_tx_head, chunk = bt_chunk();
        if (n > linear) n = linear;
        if (n > chunk) n = chunk;
        if (BT_TX_PENDING) {
            /* The previous write is still in the firmware. If it stays there,
               ask the firmware to transmit again (Tx_Int_Enable 0x5f4152). */
            go1_u32 now = bt_base->ms();
            if (!bt_tx_busy_since) bt_tx_busy_since = now;
            else if (now - bt_tx_busy_since > 1000) {
                bt_log2("transmit stuck, kick", BT_TX_PENDING);
                bt_tx_busy_since = now;
                if (++bt_tx_kicks <= 20) BT_CALL1(0x5f4152, 1);
            }
            return;
        }
        bt_tx_busy_since = 0;
        go1_u32 sent = BT_CALL2(0x247578, bt_tx + bt_tx_head, n);
        if (!sent || sent > n) return;  /* the firmware TX FIFO is still busy */
        bt_tx_head = (bt_tx_head + sent) % BT_TX;
        bt_tx_count -= sent;
    }
}

/* ---- state ---- */

static void bt_reset(go1_u32 state) {
    go1_u32 i;
    bt_state = state;
    bt_log(state == BT_OFF ? "reset: off" : "reset: linking");
    bt_since = bt_base->ms();
    bt_asked = 0;
    bt_waiting = 0;
    bt_tx_head = bt_tx_count = bt_in_count = 0;
    for (i = 0; i < BT_CONNS; i++)
        if (bt_conns[i].state != BC_FREE) bt_conns[i].state = BC_FAILED;
    for (i = 0; i < BT_HOSTS; i++) bt_hosts[i].state = 0;
}

static void bt_flush(void);

/* Throws away what the firmware FIFO still holds. It is not emptied between
   links or programs: bytes that arrived after the last program stopped
   reading (old HELLO answers, the rest of old pages) wait there, and an old
   answer must not be taken for the new one. Returns the bytes dropped. */
static go1_u32 bt_drain(void) {
    go1_u32 dropped = 0;
    for (go1_u32 round = 0; round < 16; round++) {
        go1_u32 write = BT_SPP[4], read = BT_SPP[5], avail;
        if (write >= BT_FIFO_SIZE || read >= BT_FIFO_SIZE) break;
        avail = (write + BT_FIFO_SIZE - read) % BT_FIFO_SIZE;
        if (!avail) break;
        if (avail > BT_IN) avail = BT_IN;
        if (!BT_CALL2(0x2475be, bt_in, avail)) break;
        dropped += avail;
    }
    return dropped;
}

static void bt_send_hello(void) {
    static const unsigned char hello[8] = {'G','O','1','B','T',BT_VERSION,BT_WINDOW>>8,BT_WINDOW&255};
    go1_u32 dropped;
    bt_tx_head = bt_tx_count = bt_in_count = 0;
    dropped = bt_drain();
    if (dropped) bt_log2("old bytes dropped", dropped);
    bt_frame(1, 0, hello, sizeof(hello), 0, 0);
    bt_state = BT_HELLO;
    bt_since = bt_base->ms();
    bt_log2("hello sent", ++bt_hellos);
    bt_flush();
}

static BtConn *bt_find(go1_u32 id) {
    for (go1_u32 i = 0; i < BT_CONNS; i++)
        if (bt_conns[i].state != BC_FREE && bt_conns[i].id == id) return &bt_conns[i];
    return 0;
}

static void bt_frame_in(go1_u32 type, go1_u32 id, const unsigned char *p, go1_u32 n) {
    BtConn *c = bt_find(id);
    if (type == 0x82 || type == 0x83) bt_waiting = 0;
    if (type == 0x82) {
        for (go1_u32 i = 0; i < BT_HOSTS; i++)
            if (bt_hosts[i].state == 1 && bt_hosts[i].id == id && n >= 4) {
                bt_hosts[i].ip = (go1_u32)p[0] << 24 | (go1_u32)p[1] << 16 | (go1_u32)p[2] << 8 | p[3];
                bt_hosts[i].state = 2;
                bt_hosts[i].since = bt_base->ms();
            }
    } else if (type == 0x83 && c && c->state == BC_CONNECTING) {
        c->state = n && !p[0] ? BC_CONNECTED : BC_FAILED;
        bt_log2(c->state == BC_CONNECTED ? "connected" : "connect failed", id);
    } else if (type == 0x84 && c) {
        /* The window guarantees the room; anything beyond it is a proxy bug. */
        if (c->count + n > BT_WINDOW) { c->state = BC_FAILED; return; }
        for (go1_u32 i = 0; i < n; i++) c->ring[(c->head + c->count + i) % BT_WINDOW] = p[i];
        c->count += n;
    } else if (type == 0x85 && c && (c->state == BC_CONNECTED || c->state == BC_CONNECTING)) {
        c->state = c->state == BC_CONNECTED && n && !p[0] ? BC_PEER_CLOSED : BC_FAILED;
    }
}

/* Moves bytes from the firmware FIFO into bt_in and handles whole frames. */
static void bt_receive(void) {
    for (;;) {
        go1_u32 write = BT_SPP[4], read = BT_SPP[5], avail, room, n;
        if (write >= BT_FIFO_SIZE || read >= BT_FIFO_SIZE) return;
        avail = (write + BT_FIFO_SIZE - read) % BT_FIFO_SIZE;
        room = BT_IN - bt_in_count;
        n = avail < room ? avail : room;
        if (n && !BT_CALL2(0x2475be, bt_in + bt_in_count, n)) return;
        bt_in_count += n;
        if (bt_state == BT_HELLO) {
            /* Old bytes may precede the answer: look for its exact header. */
            static const unsigned char answer[10] = {0x81,0,0,6,'G','O','1','B','T',BT_VERSION};
            go1_u32 i, k;
            for (i = 0; i + sizeof(answer) <= bt_in_count; i++) {
                for (k = 0; k < sizeof(answer) && bt_in[i+k] == answer[k]; k++) {}
                if (k == sizeof(answer)) break;
            }
            if (i + sizeof(answer) <= bt_in_count) {
                i += sizeof(answer);
                bt_state = BT_READY;
                bt_log("proxy answered: ready");
            } else if (bt_in_count >= sizeof(answer)) i = bt_in_count - (sizeof(answer)-1);
            else i = 0;
            bt_copy(bt_in, bt_in + i, bt_in_count - i);
            bt_in_count -= i;
        }
        if (bt_state == BT_READY) {
            go1_u32 at = 0;
            while (bt_in_count - at >= 4) {
                go1_u32 length = (go1_u32)bt_in[at+2] << 8 | bt_in[at+3];
                if (length > BT_MAX_DATA) {  /* lost framing: synchronise again */
                    bt_log2("bad frame, length", length);
                    bt_reset(BT_LINKING);
                    return;
                }
                if (bt_in_count - at < 4 + length) break;
                bt_frame_in(bt_in[at], bt_in[at+1], bt_in + at + 4, length);
                bt_hellos = 0;  /* the session works */
                at += 4 + length;
            }
            bt_copy(bt_in, bt_in + at, bt_in_count - at);
            bt_in_count -= at;
        }
        if (!n) return;
    }
}

/* Called from every API function: link management, receive, transmit. */
static void bt_pump(void) {
    go1_u32 now = bt_base->ms();
    if (bt_state == BT_OFF) return;
    if (BT_LINK != bt_last_link) { bt_last_link = BT_LINK; bt_log(bt_last_link ? "link up" : "link down"); }
    if (!BT_LINK) {
        if (bt_state != BT_LINKING) { bt_reset(BT_OFF); return; }  /* link lost */
        if (now - bt_since > 60000) { bt_log("no link for 60 s"); bt_state = BT_OFF; return; }
        if (!BT_SPP[1]) {  /* SPP not activated yet (it usually is after boot) */
            if (!(bt_asked & 1)) { bt_asked |= 1; bt_log("activate"); BT_CALL1(0x2474da, 2); }
        } else if (!(bt_asked & 2) || now - bt_connect_time > 10000) {
            /* The wrapper sends nothing unless activated and not linked; retried
               every 10 s while the other side does not answer. */
            bt_asked |= 2; bt_connect_time = now;
            bt_log("connect");
            BT_CALL2(0x2474f2, bt_address, 0);
        }
        return;
    }
    if (bt_state == BT_LINKING && bt_hellos >= 3) {
        bt_log("three bad starts, disconnect");
        bt_hellos = 0;
        BT_CALL0(0x5f3d90);
        bt_reset(BT_LINKING);
        return;
    }
    if (bt_state == BT_LINKING) bt_send_hello();
    else if (bt_state == BT_HELLO && now - bt_since > 8000) {
        if (bt_hellos >= 3) {
            /* The link is up but nothing comes back: drop it and connect anew. */
            bt_log("no answer to hello, disconnect");
            bt_hellos = 0;
            BT_CALL0(0x5f3d90);
            bt_reset(BT_LINKING);
            return;
        }
        bt_send_hello();
    }
    bt_flush();  /* first: the HELLO must be out before an answer can count */
    bt_receive();
    bt_flush();
    if (bt_state == BT_READY && bt_waiting && bt_base->ms() - bt_waiting > 12000) {
        /* The proxy answers every DNS and CONNECT. Silence means it lost the
           framing (it then waits for HELLO) or was restarted: start anew. */
        bt_log("proxy silent for 12 s, hello again");
        bt_reset(BT_LINKING);
        bt_hellos = 0;
    }
}

/* ---- the API functions ---- */

static go1_u32 bt_net_state(void) {
    bt_pump();
    return bt_state == BT_READY ? GO1_NET_READY : bt_state == BT_OFF ? GO1_NET_OFF : GO1_NET_CONNECTING;
}

static go1_u32 bt_net_start(void) {
    if (bt_state == BT_OFF) {
        if (!bt_callback) { BT_CALL1(0x247530, (go1_u32)bt_event); bt_callback = 1; }
        bt_hellos = 0; bt_tx_kicks = 0;
        bt_reset(BT_LINKING);
    }
    return bt_net_state();
}

static go1_u32 bt_dns(const char *host) {
    go1_u32 i, n = 0, now;
    BtHost *free_slot = 0, *oldest = &bt_hosts[0];
    bt_pump();
    if (bt_state != BT_READY) return 0;
    while (host[n]) n++;
    if (!n || n > BT_HOST_MAX) return 0;
    now = bt_base->ms();
    for (i = 0; i < BT_HOSTS; i++) {
        BtHost *h = &bt_hosts[i];
        go1_u32 k = 0;
        if (!h->state) { if (!free_slot) free_slot = h; continue; }
        while (k <= n && h->host[k] == host[k]) k++;
        if (k > n) {
            if (h->state == 1) {
                if (now - h->since > 10000) h->state = 0;  /* no answer: ask again next time */
                return 0;
            }
            if (!h->ip && now - h->since > 5000) h->state = 0;  /* failed: retry later */
            return h->ip;
        }
        if (now - h->since > now - oldest->since) oldest = h;
    }
    BtHost *h = free_slot ? free_slot : oldest;
    bt_dns_id = bt_dns_id % 255 + 1;
    if (!bt_frame(2, bt_dns_id, host, n, 0, 0)) return 0;
    bt_copy(h->host, host, n+1);
    h->state = 1; h->id = bt_dns_id; h->ip = 0; h->since = now;
    if (!bt_waiting) bt_waiting = now;
    bt_flush();
    return 0;
}

/* Handles are 0x100 | id; the id carries a generation so that late frames of
   a closed connection never reach a new one in the same slot. */
static BtConn *bt_conn(go1_u32 handle) {
    return handle >> 8 == 1 ? bt_find(handle & 255) : 0;
}

static go1_u32 bt_tcp_open(void) {
    bt_pump();
    if (bt_state != BT_READY) return 0;
    for (go1_u32 i = 0; i < BT_CONNS; i++) {
        BtConn *c = &bt_conns[i];
        if (c->state != BC_FREE) continue;
        bt_generation = bt_generation % 63 + 1;  /* 1..63: ids are never 0 */
        c->id = bt_generation << 2 | i;
        c->state = BC_OPEN; c->head = c->count = c->unacked = 0;
        return 0x100 | c->id;
    }
    return 0;
}

static go1_u32 bt_tcp_connect(go1_u32 handle, go1_u32 ipv4, go1_u32 port) {
    BtConn *c = bt_conn(handle);
    bt_pump();
    if (!c || bt_state != BT_READY) return GO1_ERROR;
    if (c->state == BC_OPEN) {
        unsigned char a[6] = {(unsigned char)(ipv4 >> 24), (unsigned char)(ipv4 >> 16), (unsigned char)(ipv4 >> 8),
                              (unsigned char)ipv4, (unsigned char)(port >> 8), (unsigned char)port};
        if (!bt_frame(3, c->id, a, 6, 0, 0)) return GO1_AGAIN;
        c->state = BC_CONNECTING;
        if (!bt_waiting) bt_waiting = bt_base->ms();
        bt_log2("tcp connect, port", port);
        bt_flush();
        return GO1_AGAIN;
    }
    return c->state == BC_CONNECTING ? GO1_AGAIN : c->state == BC_CONNECTED ? 0 : GO1_ERROR;
}

static go1_u32 bt_tcp_send(go1_u32 handle, const void *data, go1_u32 length) {
    BtConn *c = bt_conn(handle);
    bt_pump();
    if (!c || bt_state != BT_READY || c->state != BC_CONNECTED) return GO1_ERROR;
    if (!length) return 0;
    if (length > BT_MAX_DATA) length = BT_MAX_DATA;
    if (bt_tx_space() < 5) { bt_flush(); return GO1_AGAIN; }
    if (bt_tx_space() < 4 + length) length = bt_tx_space() - 4;
    bt_frame(4, c->id, data, length, 0, 0);
    bt_flush();
    return length;
}

static go1_u32 bt_tcp_recv(go1_u32 handle, void *buffer, go1_u32 length) {
    BtConn *c = bt_conn(handle);
    unsigned char *out = buffer;
    go1_u32 n = 0;
    bt_pump();
    if (!c) return GO1_ERROR;
    while (n < length && c->count) {
        out[n++] = c->ring[c->head];
        c->head = (c->head + 1) % BT_WINDOW;
        c->count--;
    }
    c->unacked += n;
    /* Give the window back in steps, or at once when the ring is empty. */
    if (c->unacked && (c->unacked >= BT_WINDOW/2 || !c->count) && bt_state == BT_READY) {
        unsigned char a[2] = {(unsigned char)(c->unacked >> 8), (unsigned char)c->unacked};
        if (bt_frame(6, c->id, a, 2, 0, 0)) { c->unacked = 0; bt_flush(); }
    }
    if (n) return n;
    if (!length) return 0;
    return c->state == BC_PEER_CLOSED ? 0 : c->state == BC_FAILED || bt_state != BT_READY ? GO1_ERROR : GO1_AGAIN;
}

static void bt_tcp_close(go1_u32 handle) {
    BtConn *c = bt_conn(handle);
    if (!c) return;
    if (bt_state == BT_READY) { bt_frame(5, c->id, 0, 0, 0, 0); bt_flush(); }
    c->state = BC_FREE;
}

/* The program's API with the network replaced, or the API itself without
   E:\BTNET.TXT. Copied through volatile: no memcpy calls. */
static const Go1Api *btnet_api(const Go1Api *api) {
    if (!bt_checked) {
        bt_checked = 1;
        bt_base = api;
        if (api->size >= __builtin_offsetof(Go1Api, alloc_static) + sizeof(void *) &&
            api->size <= sizeof(Go1Api) && bt_load_address()) {
            const volatile unsigned char *from = (const unsigned char *)api;
            volatile unsigned char *to = (unsigned char *)&bt_wrapped;
            for (go1_u32 i = 0; i < sizeof(Go1Api); i++) to[i] = i < api->size ? from[i] : 0;
            bt_wrapped.net_start = bt_net_start;
            bt_wrapped.net_state = bt_net_state;
            bt_wrapped.dns = bt_dns;
            bt_wrapped.tcp_open = bt_tcp_open;
            bt_wrapped.tcp_connect = bt_tcp_connect;
            bt_wrapped.tcp_send = bt_tcp_send;
            bt_wrapped.tcp_recv = bt_tcp_recv;
            bt_wrapped.tcp_close = bt_tcp_close;
            bt_enabled = 1;
        }
    }
    return bt_enabled ? &bt_wrapped : api;
}

/* Before the program is unloaded: the firmware must not keep a pointer into
   its code. The Bluetooth link itself stays up for the next program. */
static void btnet_close(void) {
    if (!bt_enabled) return;
    bt_log("program closes");
    for (go1_u32 i = 0; i < BT_CONNS; i++)
        if (bt_conns[i].state != BC_FREE) bt_tcp_close(0x100 | bt_conns[i].id);
    if (bt_callback) { BT_CALL0(0x247556); bt_callback = 0; }
    bt_state = BT_OFF;
}
