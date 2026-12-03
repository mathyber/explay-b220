/* S40HOME.GO1: a Series 40 style home screen on the B220 (demo).
   go1-title: S40: главный экран

   The layout follows Nokia's Series 40 UI Style Guide (Compact UI, home screen
   state): status zone with signal and battery at the top, operator name as a
   soft indicator, a large clock with the date under it, the wallpaper behind
   everything, and the three soft key labels on the wallpaper at the bottom
   (Go to - Menu - Names; the middle one bold and larger). 176x220 sits between
   the guide's 128x160 and 240x320 layouts; sizes are scaled from them.
   The wallpaper is drawn here (a gradient with soft rings), the time and date
   come from the phone's clock (api->clock). Signal and battery are fixed
   demo values: the GO1 API does not report them.
   Right soft key or the red key: exit. */
#include "go1.h"

typedef go1_u32 u32;
typedef unsigned short u16;
typedef unsigned char u8;

extern const unsigned char font_12[], font_14[], font_bold_16[], font_clock[];

#define W 176
#define H 220
#define WHITE 0xffff

static const Go1Api *api;
static u16 *screen;
static u32 shown_minute = 0xffffffffu;

/* ---------- pixels ---------- */

static u16 rgb(u32 r, u32 g, u32 b) { return (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)); }

/* color over the pixel with alpha 0..255 */
static void blend(u16 *pixel, u16 color, u32 alpha) {
    u32 back = *pixel, inverse = 255-alpha;
    u32 r = (((color >> 11) & 31)*alpha+((back >> 11) & 31)*inverse+127)/255;
    u32 g = (((color >> 5) & 63)*alpha+((back >> 5) & 63)*inverse+127)/255;
    u32 b = ((color & 31)*alpha+(back & 31)*inverse+127)/255;
    *pixel = (u16)((r << 11) | (g << 5) | b);
}

static void fill(int x, int y, int w, int h, u16 color) {
    for (int yy = y; yy < y+h; yy++)
        for (int xx = x; xx < x+w; xx++)
            if (xx >= 0 && xx < W && yy >= 0 && yy < H) screen[yy*W+xx] = color;
}

/* ---------- wallpaper: dark teal gradient with soft rings ---------- */

typedef struct Ring { int x, y, r; u32 alpha; u16 color; } Ring;
static const Ring RINGS[] = {
    {128, 120, 34, 70, 0x5e9e}, {150, 172, 20, 60, 0x7f1f}, {96, 158, 14, 55, 0x4dbb},
    {138, 70, 10, 50, 0x6efd}, {58, 190, 11, 45, 0x5e9e}, {160, 30, 7, 40, 0x7f1f},
    {112, 196, 6, 50, 0x9fdf}, {74, 132, 5, 45, 0x9fdf},
};

static void wallpaper(void) {
    for (int y = 0; y < H; y++) {
        /* top (8, 44, 56) to bottom (0, 6, 10) */
        u16 c = rgb((u32)(8-8*y/H), (u32)(44-38*y/H), (u32)(56-46*y/H));
        for (int x = 0; x < W; x++) screen[y*W+x] = c;
    }
    for (u32 k = 0; k < sizeof RINGS/sizeof RINGS[0]; k++) {
        const Ring *g = &RINGS[k];
        int r2 = g->r*g->r, inner = (g->r-2)*(g->r-2);
        for (int y = g->y-g->r; y <= g->y+g->r; y++)
            for (int x = g->x-g->r; x <= g->x+g->r; x++) {
                int dx = x-g->x, dy = y-g->y, d = dx*dx+dy*dy;
                if (x < 0 || x >= W || y < 0 || y >= H || d > r2-g->r/2) continue;  /* no lone pixels at the four ends */
                /* a faint disc, a brighter rim, a little lighter towards the upper left */
                u32 a = d >= inner ? g->alpha*2 : g->alpha/2+(u32)(g->r*g->r-d)*g->alpha/(u32)(2*r2);
                if (dx+dy < 0) a += g->alpha/4;
                blend(&screen[y*W+x], g->color, a > 255 ? 255 : a);
            }
    }
}

/* ---------- AF v1 antialiased text (tools/build_editor.py) ---------- */

static u32 rd16(const u8 *p) { return ((u32)p[0] << 8) | p[1]; }
static u32 rd32(const u8 *p) { return (rd16(p) << 16) | rd16(p+2); }

static const u8 *glyph(const u8 *font, u32 c) {
    u32 lo = 0, hi = rd16(font+6);
    while (lo < hi) {
        u32 mid = (lo+hi)/2;
        const u8 *g = font+8+mid*8;
        if (rd16(g) == c) return g;
        if (rd16(g) < c) lo = mid+1; else hi = mid;
    }
    return 0;
}

static u32 next_char(const char **s) {
    const u8 *p = (const u8 *)*s;
    u32 c = *p++;
    if (c >= 0xe0 && (p[0] & 0xc0) == 0x80 && (p[1] & 0xc0) == 0x80) { c = ((c & 15) << 12) | ((u32)(p[0] & 63) << 6) | (p[1] & 63); p += 2; }
    else if (c >= 0xc0 && (p[0] & 0xc0) == 0x80) { c = ((c & 31) << 6) | (p[0] & 63); p += 1; }
    *s = (const char *)p;
    return c;
}

static int text_width(const u8 *font, const char *s) {
    int w = 0;
    while (*s) { const u8 *g = glyph(font, next_char(&s)); w += g ? g[2] : font[3]/3; }
    return w;
}

static void character(const u8 *font, int x, int y, const u8 *g, u16 color) {
    const u8 *bits = font+8+rd16(font+6)*8+rd32(g+4);
    for (u32 row = 0; row < font[3]; row++)
        for (u32 col = 0; col < g[3]; col++) {
            int px = x+(int)col, py = y+(int)row;
            u32 i = row*g[3]+col, a = (bits[i/2] >> (i % 2 ? 0 : 4)) & 15;
            if (a && px >= 0 && px < W && py >= 0 && py < H) blend(&screen[py*W+px], color, a*17);
        }
}

/* Text with its top at y; a soft dark shadow keeps it readable on the wallpaper. */
static void text(const u8 *font, int x, int y, const char *s, u16 color) {
    for (int pass = 0; pass < 2; pass++) {
        const char *p = s;
        int at = x;
        while (*p) {
            const u8 *g = glyph(font, next_char(&p));
            if (!g) { at += font[3]/3; continue; }
            if (pass == 0) character(font, at+1, y+1, g, 0x0000);
            else character(font, at, y, g, color);
            at += g[2];
        }
    }
}

/* ---------- status zone: signal and battery (demo values) ---------- */

static void signal_icon(int x, int y, u32 bars) {
    /* antenna: a Y over a mast */
    fill(x+3, y+4, 1, 9, WHITE);
    fill(x, y, 1, 2, WHITE); fill(x+1, y+2, 1, 2, WHITE); fill(x+2, y+3, 1, 2, WHITE);
    fill(x+6, y, 1, 2, WHITE); fill(x+5, y+2, 1, 2, WHITE); fill(x+4, y+3, 1, 2, WHITE);
    for (u32 k = 0; k < 4; k++) {
        int h = 4+3*(int)k;
        fill(x+8+4*(int)k, y+13-h, 3, h, k < bars ? WHITE : rgb(70, 90, 96));
    }
}

static void battery_icon(int x, int y, u32 level) {
    u16 green = rgb(90, 220, 40);
    fill(x, y+1, 22, 1, WHITE); fill(x, y+11, 22, 1, WHITE);
    fill(x, y+1, 1, 11, WHITE); fill(x+21, y+1, 1, 11, WHITE);
    fill(x+22, y+4, 2, 5, WHITE);
    for (u32 k = 0; k < 4; k++) fill(x+2+5*(int)k, y+3, 4, 7, k < level ? green : rgb(40, 50, 54));
}

/* ---------- clock and date ---------- */

static const char *const DAYS[] = {"Пн", "Вт", "Ср", "Чт", "Пт", "Сб", "Вс"};

static void two(char *out, u32 v) { out[0] = (char)('0'+v/10 % 10); out[1] = (char)('0'+v % 10); }

/* "HH:MM" and "Ср 03-12-2026" from local seconds since 1980-01-01 (a Tuesday) */
static void clock_texts(u32 t, char *clock, char *date) {
    u32 days = t/86400, s = t % 86400, year = 1980, month = 0;
    static const u8 MONTH[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    two(clock, s/3600); clock[2] = ':'; two(clock+3, s/60 % 60); clock[5] = 0;
    const char *day = DAYS[(days+1) % 7];
    u32 d = days;
    for (;;) {
        u32 len = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0) ? 366 : 365;
        if (d < len) break;
        d -= len; year++;
    }
    for (;;) {
        u32 len = MONTH[month]+(month == 1 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
        if (d < len) break;
        d -= len; month++;
    }
    u32 n = 0;
    while (*day) date[n++] = *day++;
    date[n++] = ' ';
    two(date+n, d+1); n += 2; date[n++] = '-';
    two(date+n, month+1); n += 2; date[n++] = '-';
    two(date+n, year/100); two(date+n+2, year % 100); n += 4;
    date[n] = 0;
}

/* ---------- the screen ---------- */

static void draw(void) {
    u32 t = api->clock();
    char clock[8], date[24];
    if (t) clock_texts(t, clock, date);
    else { clock[0] = clock[1] = clock[3] = clock[4] = '-'; clock[2] = ':'; clock[5] = 0; date[0] = 0; }
    wallpaper();

    /* status zone */
    signal_icon(4, 4, 4);
    battery_icon(30, 4, 3);

    /* soft indicator, clock, date: left aligned, as on the guide's home screens */
    text(font_14, 5, 24, "Оператор", WHITE);
    int clock_y = 38;
    text(font_clock, 3, clock_y, clock, WHITE);
    text(font_14, 6, clock_y+font_clock[3]+1, date, WHITE);

    /* soft keys on the wallpaper: Go to - Menu - Names (the non-Compact labels:
       "Будильник" does not fit beside a centred "Меню" at this width) */
    int y = H-font_bold_16[3]-3;
    int side = y+(font_bold_16[3]-font_12[3])/2+1;
    text(font_12, 4, side, "Перейти", WHITE);
    text(font_bold_16, (W-text_width(font_bold_16, "Меню"))/2, y, "Меню", WHITE);
    text(font_12, W-4-text_width(font_12, "Имена"), side, "Имена", WHITE);

    api->flush(0, 0, W, H);
    shown_minute = t/60;
}

__attribute__((used, section(".entry")))
u32 go1_main(const Go1Api *program_api, u32 message, u32 parameter) {
    (void)parameter;
    api = program_api;
    if (api->version != GO1_API_VERSION || api->size < __builtin_offsetof(Go1Api, alloc_static)) return 0;
    screen = api->screen();
    if (message == GO1_OPEN) { api->timer(1000, 1); draw(); }
    else if (message == GO1_TIMER) { if (api->clock()/60 != shown_minute) draw(); }
    else if (message == GO1_PAINT) draw();
    else if (message == GO1_KEY_SOFT_RIGHT || message == GO1_KEY_END) api->exit();
    return 1;
}
