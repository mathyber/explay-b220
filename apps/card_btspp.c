/* BTSPP.GO1: probe of the firmware Bluetooth SPP client (step 1 of internet
   over Bluetooth, see docs/apps/BT_SPP_RU.md).
   go1-title: Тест BT SPP
   The stock MMI only uses SPP as a server (dial-up). Next to it the firmware
   links a client wrapper that nothing calls (0x2474da..0x247602); this program
   calls it. Turn Bluetooth on and pair the other device first, then put its
   address ("AA:BB:CC:DD:EE:FF", as Windows/Android show it) into E:\BTSPP.TXT.
   Keys: 1/2 activate SPP with role 1/2, 3 connect, 4 connect without the
   wrapper checks (3 and 4 register the event callback first, 6 does only
   that), 5 send a line,
   7 disconnect, 9 deactivate, 0 asks the link state, right soft key leaves. Every step is appended
   to E:\BTSPP.LOG before the firmware is called, with the spp_data flags,
   and every flag change is logged too, so after a reboot the last
   line names the call that failed. Received bytes are shown and logged. */
#include "go1.h"

typedef go1_u32 u32;
typedef unsigned short u16;
typedef unsigned char u8;

/* Firmware addresses (PS V02.02 B06, Thumb). */
#define FW_ACTIVATE   0x2474da  /* (role): SPP_Activate(0x4001, role) + register */
#define FW_DEINIT     0x2474e6  /* (): SPP_Deinit, refuses while linked */
#define FW_CONNECT    0x2474f2  /* (addr[6] LSB first, portpar or 0) */
#define FW_WRITE      0x247578  /* (data, len) -> bytes queued, 0 if busy */
#define FW_READ       0x2475be  /* (buffer, n): Read_FIFO copies exactly n bytes */
/* Receive FIFO: 5120 bytes at spp_data+0x60, write index +0x10 (the BT task
   advances it), read index +0x14. Read_FIFO 0x5f555e does not look at the
   write index, so the caller asks only for (write - read) mod 5120 bytes. */
#define RX_FIFO_SIZE  5120u
#define FW_DISCONNECT 0x5f3d90  /* (): SPP_Disconnect */
#define FW_LINKED     0x5f5386  /* (): 0 when an event callback is registered (+0x18) */
#define FW_CALLBACK   0x247530  /* (callback): SPP_RegisterCallback 0x5f53a8 unless one is set */
#define FW_UNCALLBACK 0x247556  /* (): SPP_ReleaseCallback 0x5f54d4 */
#define FW_SPP_CONNECT 0x5f3b98 /* (handle, CSR bdaddr, portpar or 0), no wrapper checks */
#define SPP_HANDLE    0x4001
#define SPP_STATE     0x04383574u  /* spp_data in RAM */

typedef u32 (*Fn0)(void);
typedef u32 (*Fn1)(u32);
typedef u32 (*Fn2)(u32, u32);
#define CALL0(a) (((Fn0)((a)|1u))())
#define CALL1(a, x) (((Fn1)((a)|1u))(x))
#define CALL2(a, x, y) (((Fn2)((a)|1u))((u32)(x), (u32)(y)))

static const Go1Api *api;
static u8 address[6];
static u32 have_address, role, tx, rx, sent;
static char action[40], last_rx[29], addr_text[18];
static u8 buffer[256];

/* Event callback. SPP message handlers (0x5f4046 activate, 0x5f46b0 connect,
   0x5f5014 data, ...) call it through 0x5f3eae as callback(event) with
   event = {u32 id, u8 status, u32, u32}, e.g. id 0x100c0007 activate and
   0x100c0004 connect confirmations. It probably runs in the Bluetooth task,
   not in the MMI task, so it only copies the event into a ring that the
   window timer logs; it calls nothing. The read and write wrappers refuse to
   work until a callback is registered. */
#define RING 16
static volatile u32 ring[RING][4];
static volatile u32 ring_head;
static u32 ring_tail, callback_set;

static void spp_event(const u32 *event) {
    u32 at = ring_head % RING;
    ring[at][0] = event[0];
    ring[at][1] = event[1];
    ring[at][2] = event[2];
    ring[at][3] = event[3];
    ring_head++;
}

static const u16 config_path[] = {'E',':','\\','B','T','S','P','P','.','T','X','T',0};
static const u16 log_path[] = {'E',':','\\','B','T','S','P','P','.','L','O','G',0};

static u32 length(const char *s) { u32 n = 0; while (s[n]) n++; return n; }

static void copy(char *out, u32 size, const char *s) {
    u32 i = 0;
    while (s[i] && i < size-1) { out[i] = s[i]; i++; }
    out[i] = 0;
}

static char *put_hex(char *out, u32 value, u32 digits) {
    while (digits--) *out++ = "0123456789ABCDEF"[(value >> (digits*4)) & 15];
    *out = 0;
    return out;
}

static char *put_dec(char *out, u32 value) {
    char d[12]; u32 n = 0;
    do { d[n++] = (char)('0'+value%10); value /= 10; } while (value);
    while (n) *out++ = d[--n];
    *out = 0;
    return out;
}

static char *put_str(char *out, const char *s) { while (*s) *out++ = *s++; *out = 0; return out; }

/* spp_data fields: +0 link (set by the connect confirmation), +4 role after
   the activate confirmation, +8 role asked, +0x18, +0x1c virtual COM open,
   +0x54 service state. */
static char *put_flags(char *p) {
    const volatile u8 *b = (const volatile u8 *)SPP_STATE;
    const volatile u32 *w = (const volatile u32 *)SPP_STATE;
    p = put_str(p, "L"); p = put_dec(p, b[0]);
    p = put_str(p, " A"); p = put_hex(p, w[1], 2);
    p = put_str(p, " R"); p = put_hex(p, w[2], 2);
    p = put_str(p, " C"); p = put_hex(p, w[6], 2);
    p = put_str(p, " O"); p = put_dec(p, b[0x1c]);
    p = put_str(p, " S"); return put_hex(p, w[0x54/4], 2);
}

static void log_line(const char *text) {
    u32 h = api->open_append(log_path);
    if (!h) return;
    char stamp[48];
    char *p = put_dec(stamp, api->ms());
    p = put_str(p, " [");
    p = put_flags(p);
    put_str(p, "] ");
    api->write(h, stamp, length(stamp));
    api->write(h, text, length(text));
    api->write(h, "\r\n", 2);
    api->close(h);
}

static u32 hex_digit(char c) {
    if (c >= '0' && c <= '9') return (u32)(c-'0');
    if (c >= 'a' && c <= 'f') return (u32)(c-'a'+10);
    if (c >= 'A' && c <= 'F') return (u32)(c-'A'+10);
    return 16;
}

/* "AA:BB:CC:DD:EE:FF" -> address[0]=FF .. address[5]=AA (the firmware converter
   0x5f0950 builds LAP from bytes 0..2, UAP from 3, NAP from 4..5). */
static void load_address(void) {
    char text[64];
    u32 h = api->open_wide(config_path);
    have_address = 0;
    if (!h) { copy(addr_text, sizeof(addr_text), "no E:\\BTSPP.TXT"); return; }
    u32 n = api->read(h, text, sizeof(text)-1);
    api->close(h);
    if (n == GO1_ERROR) n = 0;
    text[n] = 0;
    u8 bytes[6]; u32 count = 0, i = 0;
    while (text[i] && count < 6) {
        u32 hi = hex_digit(text[i]);
        if (hi < 16) {
            u32 lo = hex_digit(text[i+1]);
            if (lo >= 16) break;
            bytes[count++] = (u8)(hi*16+lo);
            i += 2;
        } else i++;
    }
    if (count != 6) { copy(addr_text, sizeof(addr_text), "bad BTSPP.TXT"); return; }
    char *p = addr_text;
    for (i = 0; i < 6; i++) {
        address[5-i] = bytes[i];
        p = put_hex(p, bytes[i], 2);
        if (i < 5) *p++ = ':';
    }
    *p = 0;
    have_address = 1;
}

static void text_left(u32 y, const char *s, u32 color) {
    u16 wide[40]; u32 i = 0;
    while (s[i] && i < 39) { wide[i] = (u8)s[i]; i++; }
    wide[i] = 0;
    api->text_at(4, y, wide, color);
}

static void draw(void) {
    const volatile u8 *state = (const volatile u8 *)SPP_STATE;
    const volatile u32 *word = (const volatile u32 *)SPP_STATE;
    char line[48], *p;
    api->fill(0, 0, 176, 176, 0);
    api->text(0, "BT SPP PROBE", 0xffe0);
    text_left(18, addr_text, have_address ? 0xffff : 0xf800);
    (void)state; (void)word;
    p = put_str(line, "role "); put_dec(p, role);
    text_left(34, line, 0x07ff);
    put_flags(line);
    text_left(50, line, 0x07ff);
    text_left(68, action, 0xffff);
    p = put_str(line, "TX "); p = put_dec(p, tx);
    p = put_str(p, "  RX "); put_dec(p, rx);
    text_left(86, line, 0xffff);
    text_left(102, last_rx, 0x07e0);
    text_left(124, "1/2 act 3 conn 4 direct", 0x8410);
    text_left(140, "5 send 6 cb 7 disc 9 deinit", 0x8410);
}

static void step(const char *name) {
    copy(action, sizeof(action), name);
    log_line(name);
}

static void result(const char *name, u32 value) {
    char line[40];
    char *p = put_str(line, name);
    p = put_str(p, " -> ");
    put_hex(p, value, 8);
    copy(action, sizeof(action), line);
    log_line(line);
}

static u32 ticks;
static char shown[48];

static u32 same(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

static void log_events(void) {
    while (ring_tail != ring_head) {
        char line[64], *p = put_str(line, "event");
        u32 at = ring_tail % RING, i;
        for (i = 0; i < 4; i++) { p = put_str(p, " "); p = put_hex(p, ring[at][i], 8); }
        if (ring_head - ring_tail > RING) put_str(p, " (ring overflow)");
        ring_tail++;
        log_line(line);
    }
}

static void register_callback(void) {
    step("register callback...");
    result("register callback", CALL1(FW_CALLBACK, (u32)spp_event));
    callback_set = 1;
}

static void poll(void) {
    const volatile u8 *state = (const volatile u8 *)SPP_STATE;
    char now[48];
    log_events();
    put_flags(now);
    if (!same(now, shown)) {  /* confirmations from the BT task change these */
        copy(shown, sizeof(shown), now);
        log_line("state changed");
        draw();
    }
    if (++ticks % 10 == 0) draw();
    if (!state[0]) return;  /* the read wrapper also checks this */
    const volatile u32 *word = (const volatile u32 *)SPP_STATE;
    u32 write = word[4], read = word[5];
    if (write >= RX_FIFO_SIZE || read >= RX_FIFO_SIZE) return;
    u32 n = (write + RX_FIFO_SIZE - read) % RX_FIFO_SIZE;
    if (!n) return;
    if (n > sizeof(buffer)) n = sizeof(buffer);
    if (!CALL2(FW_READ, buffer, n)) return;
    rx += n;
    char line[64];
    u32 k = 0, i;
    char *p = put_str(line, "rx ");
    p = put_dec(p, n);
    put_str(p, ": ");
    log_line(line);
    for (i = 0; i < n && k < sizeof(last_rx)-1; i++) {
        u8 c = buffer[i];
        if (c == '\r' || c == '\n') { if (k) break; continue; }
        last_rx[k++] = (c >= 32 && c < 127) ? (char)c : '.';
    }
    if (k) last_rx[k] = 0;
    u32 h = api->open_append(log_path);
    if (h) { api->write(h, buffer, n); api->write(h, "\r\n", 2); api->close(h); }
    draw();
}

static void key(u32 code) {
    if (code == GO1_1 || code == GO1_2) {
        role = code == GO1_1 ? 1 : 2;
        step(role == 1 ? "activate role 1..." : "activate role 2...");
        result("activate", CALL1(FW_ACTIVATE, role));
    } else if (code == GO1_6) {
        register_callback();
    } else if (code == GO1_3) {
        if (!have_address) { step("no address"); return; }
        if (!callback_set) register_callback();
        step("connect...");
        result("connect", CALL2(FW_CONNECT, address, 0));
    } else if (code == GO1_4) {
        /* SPP_Connect itself, without the wrapper's "activated, not linked"
           check; CSR address {u32 lap; u8 uap; u16 nap} as 0x5f0950 builds it. */
        static struct { u32 lap; u8 uap, pad; u16 nap; } csr;
        if (!have_address) { step("no address"); return; }
        if (!callback_set) register_callback();
        csr.lap = (u32)address[2] << 16 | (u32)address[1] << 8 | address[0];
        csr.uap = address[3];
        csr.nap = (u16)(address[5] << 8 | address[4]);
        step("direct connect...");
        result("direct connect", ((u32 (*)(u32, void *, u32))(FW_SPP_CONNECT|1u))(SPP_HANDLE, &csr, 0));
    } else if (code == GO1_5) {
        char line[24];
        char *p = put_str(line, "PING ");
        p = put_dec(p, ++sent);
        put_str(p, "\r\n");
        step("write...");
        u32 n = CALL2(FW_WRITE, line, length(line));
        if (n && n != GO1_ERROR) tx += n;
        result("write", n);
    } else if (code == GO1_7) {
        step("disconnect...");
        result("disconnect", CALL0(FW_DISCONNECT));
    } else if (code == GO1_9) {
        step("deinit...");
        result("deinit", CALL0(FW_DEINIT));
    } else if (code == GO1_0) {
        result("linked?", CALL0(FW_LINKED));
    } else return;
    draw();
}

__attribute__((used, section(".entry")))
u32 go1_main(const Go1Api *program_api, u32 message, u32 parameter) {
    (void)parameter;
    api = program_api;
    if (api->size < __builtin_offsetof(Go1Api, alloc_static)) {
        if (message == GO1_OPEN || message == GO1_PAINT) { api->fill(0, 0, 176, 176, 0); api->text(60, "Needs a newer firmware", 0xffff); }
        return 1;
    }
    if (message == GO1_OPEN) {
        load_address();
        copy(action, sizeof(action), "ready");
        log_line("--- BTSPP start");
        api->timer(100, 1);
        draw();
    } else if (message == GO1_PAINT) draw();
    else if (message == GO1_TIMER) poll();
    else if (GO1_KIND(message) == GO1_PRESS) {
        if (GO1_CODE(message) == GO1_SOFT_RIGHT) api->exit();
        else key(GO1_CODE(message));
    } else if (message == GO1_CLOSE) {
        api->timer(0, 0);
        /* The program's code is freed after this call: the firmware must not
           call spp_event any more. */
        if (callback_set) { result("release callback", CALL0(FW_UNCALLBACK)); callback_set = 0; }
        log_events();
        log_line("--- BTSPP close");
    }
    return 1;
}
