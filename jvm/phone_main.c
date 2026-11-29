/* JAVA.GO1: the GO1 JVM as a native SD application.
   go1-title: Java

Opening it lists the .jar files in E:\JAVA\ and runs the chosen one; with no
files there it runs E:\APP.JAR directly. Classes come from E:\JAVALIB.JAR (the
class library) and the chosen JAR. A manifest with MIDlet-1 starts
go1.Launcher, which runs the MIDlet and owns the screen; otherwise Main-Class
runs with System.out shown as a console. The VM runs a bounded slice on every
window timer tick; phone keys are posted to the MIDP event queue. When the
program ends, the list comes back. */
#include "go1.h"
#include "jvm.h"
#include "jar.h"

typedef uint32_t u32;
typedef uint16_t u16;

#define SLICE 2000           /* bytecodes between clock checks */
#define RUN_MS 30            /* VM time per tick. The firmware timer fires 2-6 ms late,
                                sometimes 20 ms: longer runs waste less. Firmware tasks
                                with higher priority preempt the VM anyway; the MMI
                                handles keys and repaints between runs. */
#define MAX_ROUNDS 150       /* SLICE rounds per tick even if the clock stands still */
#define TICK_MS 20
#ifndef YIELD_MS
/* Pause after a full tick. The real B220 has a watchdog fed by a low-priority
   task: with 1 ms between 30 ms runs that task starved and the phone reset
   (JAVA.LOG, 2026-11-14), the emulator has no watchdog. */
#define YIELD_MS 1
#endif
#define META_BASE (176*1024) /* MIDP library classes, threads, collector tables */
#define HEAP_MIN (128*1024)
#ifndef RESERVE
#define RESERVE (64*1024)    /* App Heap left to the firmware */
#endif
#define LINES 9
#define COLUMNS 28
#define GAMES 48
#define NAME_CHARS 80        /* longer names are skipped */
#define ROWS 6
#define FOLDER "E:\\JAVA\\"
#define TITLE_CHARS 40       /* MIDlet-Name shown in the list */
#define ICON 16
#define ICON_SOURCE_MAX 256  /* larger icons are not decoded */

static const Go1Api *api;
static Jvm *vm;
static void *block;
static Jar library, application;
static u32 library_file, application_file;
static int finished, midp, choosing, from_list;
/* The red key asked the MIDlet to end (destroyApp); past this ms it is closed anyway. */
#define EXIT_GRACE_MS 3000
static u32 exit_deadline;
static char console[LINES][COLUMNS+1];
static u32 row, column;
static int dirty;
static u16 games[GAMES][NAME_CHARS+1];
static u32 game_count, selected;
static Go1FindEntry entry;
/* List details from each JAR's manifest: name and icon (16x16, centred,
   scaled down by area averaging). Allocated while the list is shown and
   freed before a VM starts, so the Java heap does not lose this memory. */
typedef struct GameInfo { u16 title[TITLE_CHARS+1]; u16 pixels[ICON*ICON]; uint8_t alpha[ICON*ICON]; uint8_t has_icon; } GameInfo;
static GameInfo *infos;

static int is_launcher(const char *name) {
    const char *launcher = "go1/Launcher";
    while (*name && *name == *launcher) { name++; launcher++; }
    return *name == *launcher;
}

static u32 widen(u16 *out, const char *ascii) {
    u32 n = 0;
    while (ascii[n]) { out[n] = (unsigned char)ascii[n]; n++; }
    out[n] = 0;
    return n;
}

/* ---------- console ---------- */

static void new_line(void) {
    column = 0;
    if (++row < LINES) return;
    for (u32 i = 1; i < LINES; i++)
        for (u32 j = 0; j <= COLUMNS; j++) console[i-1][j] = console[i][j];
    row = LINES-1;
    for (u32 j = 0; j <= COLUMNS; j++) console[row][j] = 0;
}

static void put(char c) {
    dirty = 1;
    if (c == '\n') { new_line(); return; }
    if (c == '\r') return;
    if (column >= COLUMNS) new_line();
    console[row][column++] = c;
    console[row][column] = 0;
}

static void say(const char *text) { while (*text) put(*text++); }

/* JVM_PHONE_LOG builds append lines to E:\JAVA.LOG, opened and closed per line
   so that a reset loses nothing: "<ms> <event> <hex value> hf=<App Heap free>".
   For the real phone, where the emulator's probes do not reach. */
#ifdef JVM_PHONE_LOG
static u32 log_decimal(char *out, u32 v) {
    char digits[10];
    u32 n = 0, k = 0;
    do digits[n++] = (char)('0'+v%10); while ((v /= 10) != 0);
    while (n) out[k++] = digits[--n];
    return k;
}
static void plog(const char *text, u32 value) {
    u16 path[16];
    widen(path, "E:\\JAVA.LOG");
    u32 h = api->open_append(path);
    if (!h) h = api->create(path);
    if (!h) return;
    char line[128];
    u32 n = log_decimal(line, api->ms());
    line[n++] = ' ';
    while (*text && n < 60) line[n++] = *text++;
    line[n++] = ' ';
    for (int shift = 28; shift >= 0; shift -= 4) line[n++] = "0123456789abcdef"[(value >> shift) & 15];
    line[n++] = ' '; line[n++] = 'h'; line[n++] = 'f'; line[n++] = '=';
    n += log_decimal(line+n, api->heap_free());
    /* Free bytes of the firmware byte pools (ThreadX TX_BYTE_POOL +8):
       Static Byte Heap, Dynamic Base Heap (see b220 heap layout). */
    line[n++] = ' '; line[n++] = 's'; line[n++] = '=';
    n += log_decimal(line+n, *(volatile u32 *)0x042c4cc8u);
    line[n++] = ' '; line[n++] = 'b'; line[n++] = '=';
    n += log_decimal(line+n, *(volatile u32 *)0x042c4d10u);
    line[n++] = '\r'; line[n++] = '\n';
    api->write(h, line, n);
    api->close(h);
}
#define LOG(text, value) plog(text, (u32)(value))
void jvm_phone_log(const char *text, uint32_t value) { plog(text, value); }
#else
#define LOG(text, value) ((void)0)
#endif

static void draw(void) {
    api->fill(0, 0, 176, 176, 0);
    for (u32 i = 0; i < LINES; i++) if (console[i][0]) api->text(i*19, console[i], 0xffff);
    dirty = 0;
}

/* ---------- game list ---------- */

static u16 lower(u16 c) { return (c >= 'A' && c <= 'Z') || (c >= 0x410 && c <= 0x42f) ? (u16)(c+32) : c; }

static int before(const u16 *a, const u16 *b) {
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return lower(*a) < lower(*b);
}

static void scan(void) {
    u16 pattern[24];
    widen(pattern, FOLDER "*.jar");
    game_count = selected = 0;
    u32 search = api->find_first(pattern, &entry);
    if (!search) return;
    do {
        u32 length = 0;
        while (entry.name[length]) length++;
        if ((entry.attributes & GO1_ATTR_DIRECTORY) || length > NAME_CHARS) continue;
        /* Insertion keeps the list sorted by name. */
        u32 at = game_count;
        while (at > 0 && before(entry.name, games[at-1])) {
            for (u32 i = 0; i <= NAME_CHARS; i++) games[at][i] = games[at-1][i];
            at--;
        }
        for (u32 i = 0; i <= length; i++) games[at][i] = entry.name[i];
        game_count++;
    } while (game_count < GAMES && api->find_next(search, &entry) == 0);
    api->find_close(search);
}

/* After a MIDlet the whole frame buffer is its picture: clear it. */
static void clear_screen(void) {
    uint16_t *screen = api->screen();
    for (u32 i = 0; i < GO1_SCREEN_WIDTH*GO1_SCREEN_HEIGHT; i++) screen[i] = 0;
    api->flush(0, 0, GO1_SCREEN_WIDTH, GO1_SCREEN_HEIGHT);
}

/* ---------- JVM host ---------- */

static u32 archive_read(void *context, u32 offset, void *buffer, u32 length) {
    u32 handle = (u32)(uintptr_t)context;
    if (api->seek(handle, offset)) return 0;
    u32 n = api->read(handle, buffer, length);
    return n == 0xffffffffu ? 0 : n;
}
/* Once the VM runs, entries (class files, resources) are extracted into its
   heap: outside it only RESERVE is left, less than a large class file. */
static void *archive_alloc(void *context, u32 size) {
    (void)context;
    void *data = vm ? jvm_scratch_alloc(vm, size) : 0;
    return data ? data : api->alloc(size);
}
static void archive_release(void *context, void *data) {
    (void)context;
    if (!vm || !jvm_scratch_release(vm, data)) api->free(data);
}

static int open_archive(Jar *jar, u32 *handle, const u16 *path) {
    u32 h = api->open_wide(path);
    if (!h) return 0;
    u32 size = api->file_size(h);
    JarIo io = {archive_read, archive_alloc, archive_release, (void *)(uintptr_t)h, size};
    if (size == 0xffffffffu || !jar_open(jar, &io)) { api->close(h); return 0; }
    *handle = h;
    return 1;
}

/* ---------- names and icons from the manifests ---------- */

static u32 utf8_to_ucs2(const char *in, u16 *out, u32 capacity) {
    const unsigned char *p = (const unsigned char *)in;
    u32 n = 0;
    while (*p && n < capacity) {
        u32 c = *p++;
        if (c >= 0xe0 && p[0] && p[1]) { c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
        else if (c >= 0xc0 && p[0]) { c = (c & 31) << 6 | (p[0] & 63); p++; }
        else if (c >= 0x80) c = '?';
        out[n++] = c < 32 ? ' ' : (u16)c;
    }
    out[n] = 0;
    return n;
}

static void fit_icon(const u16 *src, const uint8_t *src_alpha, u32 w, u32 h, GameInfo *info) {
    for (u32 i = 0; i < ICON*ICON; i++) { info->alpha[i] = 0; info->pixels[i] = 0; }
    u32 big = w > h ? w : h, tw = w, th = h;
    if (big > ICON) { tw = (w*ICON+big/2)/big; th = (h*ICON+big/2)/big; }
    if (!tw) tw = 1;
    if (!th) th = 1;
    u32 ox = (ICON-tw)/2, oy = (ICON-th)/2;
    for (u32 ty = 0; ty < th; ty++)
        for (u32 tx = 0; tx < tw; tx++) {
            u32 x0 = tx*w/tw, x1 = (tx+1)*w/tw, y0 = ty*h/th, y1 = (ty+1)*h/th;
            if (x1 <= x0) x1 = x0+1;
            if (y1 <= y0) y1 = y0+1;
            u32 r = 0, g = 0, b = 0, a = 0, count = 0;
            for (u32 y = y0; y < y1; y++)
                for (u32 x = x0; x < x1; x++) {
                    u32 c = src[y*w+x], k = src_alpha ? src_alpha[y*w+x] : 255;
                    u32 cr = c >> 11, cg = (c >> 5) & 63, cb = c & 31;
                    r += ((cr << 3) | (cr >> 2))*k; g += ((cg << 2) | (cg >> 4))*k; b += ((cb << 3) | (cb >> 2))*k;
                    a += k; count++;
                }
            u32 at = (oy+ty)*ICON+ox+tx;
            info->alpha[at] = (uint8_t)(a/count);
            if (a) info->pixels[at] = (u16)((r/a >> 3) << 11 | (g/a >> 2) << 5 | (b/a >> 3));
        }
    info->has_icon = 1;
}

static void decode_icon(Jar *jar, const char *path, GameInfo *info) {
    while (*path == '/') path++;
    u32 size = 0;
    uint8_t *png = *path ? jar_read(jar, path, &size) : 0;
    if (!png) return;
    JvmPngInfo image;
    if (jvm_png_info(png, size, &image) && image.width <= ICON_SOURCE_MAX && image.height <= ICON_SOURCE_MAX) {
        u32 count = image.width*image.height;
        uint8_t *packed = api->alloc(image.packed_size), *raw = api->alloc(image.raw_size);
        u16 *pixels = api->alloc(count*2);
        uint8_t *alpha = image.has_alpha ? api->alloc(count) : 0;
        if (packed && raw && pixels && (alpha || !image.has_alpha) &&
            jvm_png_decode(png, size, packed, raw, pixels, alpha))
            fit_icon(pixels, alpha, image.width, image.height, info);
        if (alpha) api->free(alpha);
        if (pixels) api->free(pixels);
        if (raw) api->free(raw);
        if (packed) api->free(packed);
    }
    archive_release(0, png);
}

static void read_info(u32 index, GameInfo *info) {
    info->title[0] = 0;
    info->has_icon = 0;
    u16 path[NAME_CHARS+12];
    u32 n = widen(path, FOLDER);
    for (u32 i = 0; (path[n+i] = games[index][i]) != 0; i++) {}
    Jar jar;
    u32 handle;
    if (!open_archive(&jar, &handle, path)) return;
    u32 size = 0;
    uint8_t *manifest = jar_read(&jar, "META-INF/MANIFEST.MF", &size);
    if (manifest) {
        char value[128];
        if (jvm_manifest_value(manifest, size, "MIDlet-Name", value, sizeof(value)))
            utf8_to_ucs2(value, info->title, TITLE_CHARS);
        /* MIDlet-Icon, else the icon field of MIDlet-1: "name, icon, class". */
        char icon[96];
        if (!jvm_manifest_value(manifest, size, "MIDlet-Icon", icon, sizeof(icon))) {
            u32 at = 0, out = 0;
            if (jvm_manifest_value(manifest, size, "MIDlet-1", value, sizeof(value))) {
                while (value[at] && value[at] != ',') at++;
                if (value[at] == ',') at++;
                while (value[at] == ' ') at++;
                while (value[at] && value[at] != ',' && out+1 < sizeof(icon)) icon[out++] = value[at++];
                while (out && icon[out-1] == ' ') out--;
            }
            icon[out] = 0;
        }
        archive_release(0, manifest);
        decode_icon(&jar, icon, info);
    }
    jar_close(&jar);
    api->close(handle);
}

static void free_infos(void) {
    if (infos) { api->free(infos); infos = 0; }
}

static void load_infos(void) {
    free_infos();
    if (!game_count || api->size < __builtin_offsetof(Go1Api, alloc_static)) return;
    infos = api->alloc(game_count*sizeof(GameInfo));
    if (!infos) return;
    for (u32 i = 0; i < game_count; i++) read_info(i, &infos[i]);
}

static void draw_icon(u32 x, u32 y, const GameInfo *info) {
    u16 *screen = api->screen();
    for (u32 row = 0; row < ICON; row++)
        for (u32 col = 0; col < ICON; col++) {
            u32 i = row*ICON+col, a = info->alpha[i];
            if (!a) continue;
            u16 *target = screen+(y+row)*GO1_SCREEN_WIDTH+x+col, front = info->pixels[i], back = *target;
            if (a < 255) {
                u32 r = ((u32)(front >> 11)*a+(u32)(back >> 11)*(255-a))/255;
                u32 g = ((u32)((front >> 5) & 63)*a+(u32)((back >> 5) & 63)*(255-a))/255;
                u32 b = ((u32)(front & 31)*a+(u32)(back & 31)*(255-a))/255;
                front = (u16)(r << 11 | g << 5 | b);
            }
            *target = front;
        }
    api->flush(x, y, ICON, ICON);
}

static void draw_list(void) {
    static const u16 title[] = {'J', 'a', 'v', 'a', 0};
    api->fill(0, 0, 176, 176, 0);
    api->text_wide(2, title, 0xffe0);
    if (!game_count) {
        api->text(50, "No games", 0xffff);
        api->text(76, "Put .jar files into", 0xffff);
        api->text(96, FOLDER, 0x07ff);
        return;
    }
    u32 first = selected/ROWS*ROWS;
    for (u32 i = 0; i < ROWS && first+i < game_count; i++) {
        u32 y = 28+i*22, current = first+i == selected;
        u16 shown[NAME_CHARS+1];
        u32 n = 0;
        const GameInfo *info = infos ? &infos[first+i] : 0;
        const u16 *name = info && info->title[0] ? info->title : games[first+i];
        while ((shown[n] = name[n]) != 0) n++;
        if (name == games[first+i] && n > 4 && shown[n-4] == '.') shown[n-4] = 0;  /* hide ".jar" */
        if (current) api->fill(0, y-1, 176, 21, 0x2104);
        u32 color = current ? 0x07ff : 0xffff;
        /* Capitals take rows +3..+11 of the text box: +2 centres them in the bar y-1..y+19. */
        if (info) {
            api->text_at(28, y+2, shown, color);
            if (info->has_icon) draw_icon(6, y+1, info);
        } else api->text_wide(y+2, shown, color);
    }
    if (game_count > ROWS) {
        char page[8];
        u32 at = 0, value = first/ROWS+1, pages = (game_count+ROWS-1)/ROWS;
        if (value >= 10) page[at++] = (char)('0'+value/10);
        page[at++] = (char)('0'+value%10);
        page[at++] = '/';
        if (pages >= 10) page[at++] = (char)('0'+pages/10);
        page[at++] = (char)('0'+pages%10);
        page[at] = 0;
        api->text(156, page, 0x8410);
    }
}

static uint8_t *host_read(void *context, const char *path, uint32_t *size) {
    (void)context;
    LOG(path, 0);
    uint8_t *data = library_file ? jar_read(&library, path, size) : 0;
    if (!data && application_file) data = jar_read(&application, path, size);
    LOG("read", data ? *size : 0xffffffffu);
    return data;
}
static void host_release(void *context, uint8_t *data) { archive_release(context, data); }

static int host_stream(void *context, const char *path, JarStream *stream, uint32_t *size) {
    (void)context;
    LOG(path, 1);
    return (library_file && jar_stream_open(&library, path, stream, size)) ||
           (application_file && jar_stream_open(&application, path, stream, size));
}

static void host_write(void *context, int stream, const char *bytes, uint32_t length) {
    (void)context; (void)stream;
    for (u32 i = 0; i < length; i++) {
        unsigned char c = (unsigned char)bytes[i];
        if (c < 0x80) put((char)c);
        else if ((c & 0xc0) == 0xc0) put('?');  /* one mark per non-ASCII character */
    }
}

static uint32_t host_ms(void *context) { (void)context; return api->ms(); }

/* System.currentTimeMillis: the RTC (api->clock, local seconds from 1980-01-01)
   read once when the VM starts, then only the millisecond counter. Games step
   their world by the difference between two calls, so the value must never jump:
   following the RTC (it once re-synced when the two drifted 2 s apart) moved
   GAZila's bus by seconds at a time in the emulator, whose RTC follows the PC
   clock while the counter follows guest time. A clock change shows after a
   restart of the MIDlet. */
static uint32_t now_ms0, now_s0;
static int now_set;
static int64_t host_now(void *context) {
    (void)context;
    uint32_t ms = api->ms();
    if (!now_set) { now_ms0 = ms; now_s0 = api->clock(); now_set = 1; }
    return ((int64_t)now_s0+315532800)*1000+(uint32_t)(ms-now_ms0);  /* +1970..1980 */
}
/* MIDlets draw into a back buffer; a flush copies the finished rectangle to the
   window's screen buffer and then asks the firmware to show it. The firmware
   sends the screen buffer to the LCD later, so drawing straight into it showed
   frames still being painted (Age of Empires III redraws its menu all the time). */
static u16 *back;

/* A frame row: 32-bit words, 8 pixels per step, where both rows are equally aligned
   (always for the back buffer and the screen); per pixel only at the edges. */
static void copy_pixels(u16 *to, const u16 *from, u32 n) {
    if (((uintptr_t)to ^ (uintptr_t)from) & 2) { while (n--) *to++ = *from++; return; }
    if ((uintptr_t)to & 2 && n) { *to++ = *from++; n--; }
    u32 *t = (u32 *)to;
    const u32 *f = (const u32 *)from;
    for (; n >= 8; n -= 8, t += 4, f += 4) {
        u32 a = f[0], b = f[1], c = f[2], d = f[3];
        t[0] = a; t[1] = b; t[2] = c; t[3] = d;
    }
    to = (u16 *)t; from = (const u16 *)f;
    while (n--) *to++ = *from++;
}
static uint16_t *host_screen(void *context) { (void)context; return back ? back : api->screen(); }
static u32 frames;  /* flushes so far: a MIDlet's frames */
static void release_held(int all);
static void host_flush(void *context, int x, int y, int w, int h) {
    (void)context;
    frames++;
    if (back) {
        if (x < 0) { w += x; x = 0; }
        if (y < 0) { h += y; y = 0; }
        if (x+w > JVM_SCREEN_WIDTH) w = JVM_SCREEN_WIDTH-x;
        if (y+h > JVM_SCREEN_HEIGHT) h = JVM_SCREEN_HEIGHT-y;
        if (w <= 0 || h <= 0) return;
        u16 *screen = api->screen();
        for (int row = y; row < y+h; row++) copy_pixels(screen+row*JVM_SCREEN_WIDTH+x, back+row*JVM_SCREEN_WIDTH+x, (u32)w);
    }
    api->flush((u32)x, (u32)y, (u32)w, (u32)h);
}

/* Phone key code to a MIDP key code (0 when unmapped). */
static int midp_key(u32 code) {
    switch (code) {
    case GO1_UP: return JVM_KEY_UP;
    case GO1_DOWN: return JVM_KEY_DOWN;
    case GO1_LEFT: return JVM_KEY_LEFT;
    case GO1_RIGHT: return JVM_KEY_RIGHT;
    case GO1_OK: return JVM_KEY_FIRE;
    case GO1_SOFT_LEFT: return JVM_KEY_SOFT_LEFT;
    case GO1_SOFT_RIGHT: return JVM_KEY_SOFT_RIGHT;
    case GO1_STAR: return '*';
    case GO1_HASH: return '#';
    case GO1_0: return '0';
    default: return code >= GO1_1 && code <= GO1_9 ? (int)('1'+code-GO1_1) : 0;
    }
}

/* A release is held back until the MIDlet has drawn two frames since the press
   (at most HOLD_MAX_MS): games that poll "is the key down" once per frame
   (Age of Empires III's menus) missed short presses whose press and release
   both fell between two of their frames. Two, because the first may have begun
   before the press. */
#define HOLD_MAX_MS 500
#define HELD_KEYS 8
static struct { int code; u32 frames, ms, released; } held[HELD_KEYS];

static void release_held(int all) {
    for (u32 i = 0; i < HELD_KEYS; i++) {
        if (!held[i].code || !held[i].released) continue;
        if (!all && frames-held[i].frames < 2 && api->ms()-held[i].ms < HOLD_MAX_MS) continue;
        jvm_post_event(vm, JVM_KEY_RELEASED, held[i].code);
        held[i].code = 0;
    }
}

/* Keys pressed since the VM started. The release (and repeats) of a key pressed
   before, such as OK that launched the game from the list, are not the MIDlet's:
   a phone never sends keyReleased without keyPressed. Opera Mini feeds such
   events into a buffer it shares with its worker thread without a common lock;
   the stray release at startup raced the worker and killed it (index past the
   end), leaving the loading screen forever. */
static int down[HELD_KEYS];

static int was_pressed(int code, int forget) {
    for (u32 i = 0; i < HELD_KEYS; i++)
        if (down[i] == code) { if (forget) down[i] = 0; return 1; }
    return 0;
}

static void key(u32 message) {
    int code = midp_key(GO1_CODE(message)), type = 0;
    switch (GO1_KIND(message)) {
    case GO1_PRESS: type = JVM_KEY_PRESSED; break;
    case GO1_RELEASE: case GO1_LONG_RELEASE: type = JVM_KEY_RELEASED; break;
    case GO1_REPEAT: type = JVM_KEY_REPEATED; break;
    default: break;
    }
    if (!code || !type) return;
    if (type == JVM_KEY_PRESSED) {
        if (!was_pressed(code, 0))
            for (u32 k = 0; k < HELD_KEYS; k++) if (!down[k]) { down[k] = code; break; }
    } else if (!was_pressed(code, type == JVM_KEY_RELEASED)) return;
    u32 i = 0;
    while (i < HELD_KEYS && held[i].code != code) i++;
    if (type == JVM_KEY_PRESSED) {
        if (i < HELD_KEYS && held[i].released) { jvm_post_event(vm, JVM_KEY_RELEASED, code); held[i].code = 0; }
        for (i = 0; i < HELD_KEYS && held[i].code; i++) {}
        if (i < HELD_KEYS) { held[i].code = code; held[i].frames = frames; held[i].ms = api->ms(); held[i].released = 0; }
    } else if (type == JVM_KEY_RELEASED && i < HELD_KEYS) {
        held[i].released = 1;
        release_held(0);
        return;  /* delivered by release_held, now or later */
    }
    jvm_post_event(vm, type, code);
}

/* Class metadata outside the VM block: the Static Byte Heap, then App Heap blocks
   the VM block did not take (it takes the largest one only; others are free too,
   and the list's memory comes back after the launch), always leaving RESERVE. */
#define EXTRAS 24
static void *extras[EXTRAS];
static void *host_alloc_extra(void *context, uint32_t bytes) {
    (void)context;
    u32 i = 0;
    while (i < EXTRAS && extras[i]) i++;
    if (i == EXTRAS) return 0;
#ifndef JVM_NO_STATIC
    if (api->size >= __builtin_offsetof(Go1Api, alloc_static)+sizeof(void *)) extras[i] = api->alloc_static(bytes);
#endif
    if (!extras[i] && api->heap_free() >= bytes+RESERVE) extras[i] = api->alloc(bytes);
    return extras[i];
}

static void shutdown(void) {
    LOG("shutdown", vm != 0);
    api->timer(0, 0);
    for (u32 i = 0; i < EXTRAS; i++) if (extras[i]) { api->free(extras[i]); extras[i] = 0; }
    if (library_file) { jar_close(&library); api->close(library_file); library_file = 0; }
    if (application_file) { jar_close(&application); api->close(application_file); application_file = 0; }
    if (block) { api->free(block); block = 0; }
    if (back) { api->free(back); back = 0; }
    vm = 0;
}

/* ---------- files and network for go1.Files / go1.Net (GO1 API from 2026-11-06) ---------- */

static void wide_path(const char *s, u16 *out, u32 capacity) {
    const unsigned char *p = (const unsigned char *)s;
    u32 n = 0;
    while (*p && n+1 < capacity) {
        u32 c = *p++;
        if (c >= 0xe0 && p[0] && p[1]) { c = (c & 15) << 12 | (p[0] & 63) << 6 | (p[1] & 63); p += 2; }
        else if (c >= 0xc0 && p[0]) { c = (c & 31) << 6 | (p[0] & 63); p++; }
        out[n++] = (u16)c;
    }
    out[n] = 0;
}

/* The red key leaving a MIDlet appends where every Java thread stands to
   E:\JAVA\THREADS.TXT: state, the monitor it waits on, its frames (method@pc).
   For a MIDlet that hangs (Opera Mini on "Подключение" now and then). */
static void dump_threads(void) {
    char *text = api->alloc(4096);
    if (!text) return;
    jvm_debug_threads(vm, text, 4096);
    u16 path[24];
    wide_path("E:\\JAVA\\THREADS.TXT", path, 24);
    u32 h = api->open_append(path);
    if (!h) h = api->create(path);
    if (h) {
        u32 n = 0;
        while (text[n]) n++;
        api->write(h, "-- red key\r\n", 12);
        api->write(h, text, n);
        api->close(h);
    }
    api->free(text);
}

static uint32_t io_open(void *context, const char *path, int mode) {
    (void)context;
    u16 wide[300];
    wide_path(path, wide, 300);
    switch (mode) {
    case JVM_FILE_READ: return api->open_wide(wide);
    case JVM_FILE_CREATE: return api->create(wide);
    case JVM_FILE_UPDATE: return api->open_update(wide);
    case JVM_FILE_APPEND: return api->open_append(wide);
    default: return 0;
    }
}
static uint32_t io_read(void *context, uint32_t file, void *buffer, uint32_t length) {
    (void)context;
    return api->read(file, buffer, length);
}
static uint32_t io_write(void *context, uint32_t file, const void *data, uint32_t length) {
    (void)context;
    return api->write(file, data, length);
}
static int io_seek(void *context, uint32_t file, uint32_t position) { (void)context; return api->seek(file, position) ? -1 : 0; }
static uint32_t io_size(void *context, uint32_t file) { (void)context; return api->file_size(file); }
static void io_close(void *context, uint32_t file) { (void)context; api->close(file); }
static int io_remove(void *context, const char *path) {
    (void)context;
    u16 wide[300];
    wide_path(path, wide, 300);
    return api->remove(wide) ? -1 : 0;
}
/* Success also when the folder is already there. */
static int io_make_dir(void *context, const char *path) {
    (void)context;
    u16 wide[300];
    wide_path(path, wide, 300);
    if (!api->make_dir(wide)) return 0;
    u32 search = api->find_first(wide, &entry);
    if (!search) return -1;
    api->find_close(search);
    return entry.attributes & GO1_ATTR_DIRECTORY ? 0 : -1;
}
static uint32_t io_net_start(void *context) { (void)context; return api->net_start(); }
static uint32_t io_net_state(void *context) { (void)context; return api->net_state(); }
static uint32_t io_dns(void *context, const char *host) { (void)context; return api->dns(host); }
static uint32_t io_tcp_open(void *context) { (void)context; return api->tcp_open(); }
static uint32_t io_tcp_connect(void *context, uint32_t socket, uint32_t ipv4, uint32_t port) {
    (void)context;
    return api->tcp_connect(socket, ipv4, port);
}
static uint32_t io_tcp_send(void *context, uint32_t socket, const void *data, uint32_t length) {
    (void)context;
    return api->tcp_send(socket, data, length);
}
static uint32_t io_tcp_recv(void *context, uint32_t socket, void *buffer, uint32_t length) {
    (void)context;
    return api->tcp_recv(socket, buffer, length);
}
static void io_tcp_close(void *context, uint32_t socket) { (void)context; api->tcp_close(socket); }
static const JvmIo phone_io = {io_open, io_read, io_write, io_seek, io_size, io_close, io_remove, io_make_dir,
                               io_net_start, io_net_state, io_dns, io_tcp_open, io_tcp_connect, io_tcp_send, io_tcp_recv, io_tcp_close};

static void start(const u16 *path) {
    free_infos();
    static JvmHost host = {host_read, host_release, host_write, host_ms, 0, host_screen, host_flush, host_stream, 0, 0,
                           host_alloc_extra};
    /* Older loaders lack file writing and the network: go1.Files/Net then throw IOException. */
    /* Files, network and clock: loaders from 2026-11-06 (up to rename). */
    int full = api->size >= __builtin_offsetof(Go1Api, alloc_static);
    host.io = full ? &phone_io : 0;
    host.now = full ? host_now : 0;
    u16 library_path[20];
    row = column = 0;
    for (u32 i = 0; i < LINES; i++) console[i][0] = 0;
    finished = 0;
    midp = 0;
    choosing = 0;
    widen(library_path, "E:\\JAVALIB.JAR");
    if (!open_archive(&library, &library_file, library_path)) { say("No E:\\JAVALIB.JAR\n"); finished = 1; return; }
    if (!open_archive(&application, &application_file, path)) { say("Cannot open the JAR\n"); finished = 1; return; }
    char name[128];
    if (!jvm_main_class(&host, name, sizeof(name))) { say("No MIDlet-1 or Main-Class\n"); finished = 1; return; }
    midp = is_launcher(name);
    LOG("main", midp);
    if (midp) say("Loading MIDlet...\n");
    /* Metadata grows with the application's classes (measured: about 1.4 bytes
       per class file byte plus the library); the heap gets the rest. */
    u32 meta = META_BASE+jar_class_bytes(&application)/5*7;
    if (midp) {
        /* From the Static Byte Heap when the loader has it: the App Heap is the VM's. */
#ifdef JVM_NO_STATIC
        back = 0;
#else
        back = api->size >= __builtin_offsetof(Go1Api, alloc_static)+sizeof(void *) ? api->alloc_static(JVM_SCREEN_WIDTH*JVM_SCREEN_HEIGHT*2) : 0;
#endif
        if (!back) back = api->alloc(JVM_SCREEN_WIDTH*JVM_SCREEN_HEIGHT*2);
        if (!back) { say("Not enough memory\n"); finished = 1; return; }
        u16 *screen = api->screen();
        for (u32 i = 0; i < JVM_SCREEN_WIDTH*JVM_SCREEN_HEIGHT; i++) back[i] = screen[i];
    }
    u32 available = api->heap_free();
    if (available < meta+RESERVE+HEAP_MIN) { say("Not enough memory\n"); finished = 1; return; }
    u32 bytes = available-RESERVE;
    block = api->alloc(bytes);
    LOG("heap", bytes);
    now_set = 0;  /* currentTimeMillis reads the RTC again for this VM */
    for (u32 i = 0; i < HELD_KEYS; i++) held[i].code = down[i] = 0;
    vm = block ? jvm_create(&host, block, bytes, meta) : 0;
    if (!vm) { LOG("no vm", 0); say("VM creation failed\n"); finished = 1; return; }
    if (!jvm_start_main(vm, name)) { LOG(jvm_error(vm), 0); say("VM: "); say(jvm_error(vm)); put('\n'); finished = 1; return; }
    LOG("started", meta);
    api->timer(1, 0);  /* first tick; every tick arms the next one */
}

static void launch(u32 index) {
    u16 path[NAME_CHARS+12];
    u32 n = widen(path, FOLDER);
    for (u32 i = 0; (path[n+i] = games[index][i]) != 0; i++) {}
    start(path);
    draw();
}

/* Program over: back to the list it came from, or to SD Apps. */
static void done(void) {
    exit_deadline = 0;
    shutdown();
    if (!from_list) { api->exit(); return; }
    clear_screen();
    choosing = 1;
    finished = 0;
    midp = 0;
    load_infos();
    draw_list();
}

static void open_list(void) {
    scan();
    from_list = game_count > 0;
    u16 fallback[16];
    widen(fallback, "E:\\APP.JAR");
    u32 old = from_list ? 0 : api->open_wide(fallback);
    if (old) { api->close(old); start(fallback); draw(); return; }
    choosing = 1;
    load_infos();
    draw_list();
}

static void choose(u32 message) {
    u32 kind = GO1_KIND(message), code = GO1_CODE(message);
    if (kind != GO1_PRESS && kind != GO1_REPEAT) return;
    if (code == GO1_SOFT_RIGHT && kind == GO1_PRESS) { api->exit(); return; }
    if (!game_count) return;
    if (code == GO1_UP || code == GO1_2) selected = selected ? selected-1 : game_count-1;
    else if (code == GO1_DOWN || code == GO1_8) selected = selected+1 < game_count ? selected+1 : 0;
    else if ((code == GO1_OK || code == GO1_SOFT_LEFT || code == GO1_5) && kind == GO1_PRESS) { launch(selected); return; }
    else return;
    draw_list();
}

/* A one-shot timer per tick instead of a periodic one: with work left the VM runs
   again almost at once (the MMI handles queued keys and repaints in between), and
   the periodic 20 ms timer lost ticks while the VM ran (measured 42 a second).
   With every thread asleep it waits for the next wake-up, at most TICK_MS. */
static void next_tick(int status) {
    u32 delay = TICK_MS;
    if (status == JVM_RUNNING) delay = YIELD_MS;
    else {
        u32 wake = jvm_next_wake(vm), now = api->ms();
        if (wake != 0xffffffffu) delay = (int32_t)(wake-now) <= 1 ? 1 : wake-now < TICK_MS ? wake-now : TICK_MS;
    }
    api->timer(delay, 0);
}

#ifdef JVM_PHONE_LOG
static u32 log_at, log_ticks, log_longest;
#endif

static void tick(void) {
    if (!vm || finished) return;
    if (exit_deadline && (int32_t)(api->ms()-exit_deadline) >= 0) { done(); return; }
    release_held(0);
    /* Run by the clock, not a fixed bytecode count: a fixed count capped the VM
       below what the CPU can do (the interpreter got faster, the cap stayed). */
    u32 start = api->ms();
    int status;
    u32 rounds = 0;
    do status = jvm_run(vm, SLICE);
    while (status == JVM_RUNNING && api->ms()-start < RUN_MS && ++rounds < MAX_ROUNDS);
#ifdef JVM_PHONE_LOG
    log_ticks++;
    if (api->ms()-start > log_longest) log_longest = api->ms()-start;
    if (api->ms()-start > 300) LOG("long tick", api->ms()-start);
    if (api->ms()-log_at >= 1000) {  /* ticks in the last second << 16 | longest tick ms */
        LOG(status == JVM_RUNNING ? "run" : "wait", log_ticks << 16 | log_longest);
        log_at = api->ms(); log_ticks = log_longest = 0;
    }
#endif
    /* An uncaught exception or VM error brings the console back over the MIDlet. */
    if (midp && (status == JVM_ERROR || jvm_uncaught(vm))) { LOG("uncaught", status); midp = 0; dirty = 1; }
    if (status == JVM_DONE && midp) done();
    else if (status == JVM_DONE) { say("[finished]\n"); finished = 1; api->timer(0, 0); }
    else if (status == JVM_ERROR) { LOG(jvm_error(vm), 0); say("VM: "); say(jvm_error(vm)); put('\n'); finished = 1; api->timer(0, 0); }
    else if (vm && !finished) next_tick(status);
}

__attribute__((used, section(".entry")))
u32 go1_main(const Go1Api *program_api, u32 message, u32 parameter) {
    /* Emulator probes only (the loader never sends it): Java threads and JIT
       totals as text into the 4 KB at parameter (jvm_debug_threads). */
    if (message == 0xdeb6) { if (vm) jvm_debug_threads(vm, (char *)parameter, 4096); return 0; }
    api = program_api;  /* the loader picks GPRS or Bluetooth (BT_NET_RU.md) */
    if (api->version != GO1_API_VERSION) return 0;
    /* Older loaders lack file search and UCS-2 calls; text and exit always exist. */
    if (api->size < __builtin_offsetof(Go1Api, text_at)) {
        if (message == GO1_OPEN || message == GO1_PAINT) {
            api->fill(0, 0, 176, 176, 0);
            api->text(50, "JAVA.GO1 needs", 0xffff);
            api->text(72, "a newer firmware", 0xffff);
            api->text(110, "OK: back", 0x07ff);
        } else if (message == GO1_KEY_OK) api->exit();
        return 1;
    }
    if (message != GO1_TIMER && message != GO1_PAINT && !GO1_IS_KEY(message)) LOG("message", message);
    if (message == GO1_CLOSE) { shutdown(); free_infos(); return 1; }
    if (message == GO1_OPEN) { open_list(); return 1; }
    if (choosing) {
        if (message == GO1_KEY_END) { api->exit(); return 1; }
        if (GO1_IS_KEY(message)) choose(message);
        else if (message == GO1_PAINT) draw_list();
        return 1;
    }
    /* Red key, as on phones of the time: a MIDlet gets destroyApp(true) and has
       EXIT_GRACE_MS to finish; a second press, or a console program, ends at once. */
    /* GO1_KEEP: the loader would end the VM at once on the red key. */
    if (message == GO1_KEY_END) {
        if (vm && midp && !finished && !exit_deadline) {
            dump_threads();
            jvm_post_event(vm, JVM_EXIT, 0);
            exit_deadline = api->ms()+EXIT_GRACE_MS;
            if (!exit_deadline) exit_deadline = 1;
            return GO1_KEEP;
        }
        done();
        return from_list ? GO1_KEEP : 1;  /* back to the JAR list, or out */
    }
    if (message == (GO1_RELEASE | GO1_END)) return GO1_KEEP;
    if (message == GO1_TIMER) tick();
    else if (GO1_IS_KEY(message) && vm && !finished) key(message);
    else if (message == GO1_KEY_OK && finished) { done(); return 1; }
    else if (message == GO1_PAINT && midp && vm && !finished) jvm_post_event(vm, JVM_REPAINT, 1);
    if (choosing || (midp && !finished)) return 1;  /* the list or the MIDlet owns the screen */
    if (dirty || message == GO1_PAINT) draw();
    return 1;
}
