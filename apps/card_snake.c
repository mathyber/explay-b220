#include "go1.h"
/* go1-title: Змейка */

#define COLS 22
#define ROWS 27
#define CELLS (COLS * ROWS)
#define GREEN 0x9dc7
#define BLACK 0x0000
enum { PLAY, PAUSE, LOST, WON };
static const Go1Api *api;
static unsigned short body[CELLS]; /* head first, cell = y * COLS + x */
static unsigned length, direction, pending, food, state, random_state, timer_id;

static int occupied(unsigned cell, unsigned count) {
    unsigned i;
    for (i = 0; i < count; ++i) if (body[i] == cell) return 1;
    return 0;
}

static void place_food(void) {
    unsigned cell;
    random_state = random_state * 1664525u + 1013904223u;
    cell = (random_state >> 8) % CELLS;
    /* Bounded search also works when only one cell is empty. */
    while (occupied(cell, length)) cell = (cell + 1) % CELLS;
    food = cell;
}

static void restart(void) {
    unsigned i;
    length = 4;
    for (i = 0; i < length; ++i) body[i] = 13 * COLS + 10 - i;
    direction = pending = 1; /* up, right, down, left */
    state = PLAY;
    place_food();
    timer_id = api->timer(180, 1);
}

/* fill() is limited to the old client area: use the full LCD buffer instead. */
static void rect(unsigned short *screen, unsigned x, unsigned y,
                 unsigned w, unsigned h, unsigned color) {
    unsigned xx, yy;
    for (yy = y; yy < y + h; ++yy)
        for (xx = x; xx < x + w; ++xx) screen[yy * 176 + xx] = color;
}

static void draw(void) {
    unsigned i, x, y;
    unsigned short *screen = api->screen();
    if (!screen) return;
    rect(screen, 0, 0, 176, 220, GREEN);
    /* Two-pixel borders enclose a 22 by 27 grid using the whole display. */
    rect(screen, 0, 0, 176, 2, BLACK);
    rect(screen, 0, 218, 176, 2, BLACK);
    for (i = 0; i < length; ++i) {
        x = (body[i] % COLS) * 8;
        y = 2 + (body[i] / COLS) * 8;
        rect(screen, x, y, 8, 8, BLACK);
    }
    x = (food % COLS) * 8;
    y = 2 + (food / COLS) * 8;
    if (state != WON) rect(screen, x + 1, y + 1, 6, 6, BLACK);
    if (state != PLAY) {
        char score[16] = "SCORE ";
        char digits[4];
        unsigned n = length - 4, count = 0, at = 6;
        do { digits[count++] = (char)('0' + n % 10); n /= 10; } while (n);
        while (count) score[at++] = digits[--count];
        score[at] = 0;
        rect(screen, 8, 64, 160, 98, GREEN);
        api->text(68, state == PAUSE ? "PAUSE" : state == WON ? "YOU WIN" : "GAME OVER", BLACK);
        api->text(94, score, BLACK);
        api->text(120, state == PAUSE ? "OK: CONTINUE" : "OK: NEW GAME", BLACK);
        api->text(144, "RIGHT SOFT: EXIT", BLACK);
    }
    api->flush(0, 0, 176, 220);
}

static void step(void) {
    int x = body[0] % COLS, y = body[0] / COLS;
    unsigned next, grow, i;
    direction = pending;
    if (direction == 0) --y;
    else if (direction == 1) ++x;
    else if (direction == 2) ++y;
    else --x;
    if (x < 0 || x >= COLS || y < 0 || y >= ROWS) { state = LOST; return; }
    next = (unsigned)y * COLS + (unsigned)x;
    grow = next == food;
    /* Moving into the departing tail is legal when not eating. */
    if (occupied(next, length - (grow ? 0 : 1))) { state = LOST; return; }
    if (grow) ++length;
    for (i = length - 1; i; --i) body[i] = body[i - 1];
    body[0] = (unsigned short)next;
    if (length == CELLS) state = WON;
    else if (grow) place_food();
}

__attribute__((used, section(".entry")))
go1_u32 go1_main(const Go1Api *program_api, go1_u32 message, go1_u32 parameter) {
    unsigned key, turn = 4;
    api = program_api;
    if (message == GO1_CLOSE) { api->timer(0, 0); return 1; }
    if (message == GO1_OPEN) {
        random_state = api->ms();
        restart();
    } else if (message == GO1_TIMER) {
        if (parameter != timer_id || state != PLAY) return 1;
        step();
        if (state == LOST || state == WON) api->timer(0, 0);
    } else if (GO1_KIND(message) == GO1_PRESS) {
        key = GO1_CODE(message);
        if (key == GO1_SOFT_RIGHT || key == GO1_END) { api->exit(); return 1; }
        if (key == GO1_OK || key == GO1_5 || key == GO1_SOFT_LEFT) {
            if (state == LOST || state == WON) restart();
            else {
                state = state == PLAY ? PAUSE : PLAY;
                timer_id = api->timer(state == PLAY ? 180 : 0, 1);
            }
        } else if (state == PLAY) {
            if (key == GO1_UP || key == GO1_2) turn = 0;
            if (key == GO1_RIGHT || key == GO1_6) turn = 1;
            if (key == GO1_DOWN || key == GO1_8) turn = 2;
            if (key == GO1_LEFT || key == GO1_4) turn = 3;
            /* Only one turn per tick; rapid presses cannot reverse the snake. */
            if (turn < 4 && pending == direction && turn != ((direction + 2) % 4)) pending = turn;
        }
    } else if (message != GO1_PAINT) return 1;
    draw();
    return 1;
}
