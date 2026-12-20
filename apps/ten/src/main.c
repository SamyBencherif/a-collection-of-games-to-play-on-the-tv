/* TEN, ported from the TIC-80 cartridge by Samy Bencherif (a rewrite of tengame.info).
   The rules and layout follow the Lua original closely. Drawing goes through small stand-ins
   for TIC-80's cls/rect/circ/spr/print that work in the cartridge's 240x136 coordinates and
   draw smoothly at the TV's resolution. Palette and pixel art are read from ten.tic. */
#include "input.c"
#include "sound.h"
#include <math.h>
#include <stdlib.h>


/* ---------- the cartridge ---------- */
static uint32_t pal[16];
static uint8_t sheet[512][64];          /* 8x8 pixels per sprite, 0-255 tiles, 256-511 sprites */

static bool load_cart(const char *path) {
    FILE *f = fopen(path, "rb");
    static uint8_t d[1 << 17];
    size_t n = f ? fread(d, 1, sizeof d, f) : 0;
    if (f) fclose(f);
    bool palette = false;
    for (size_t i = 0; i + 4 <= n;) {
        int type = d[i] & 31, size = d[i + 1] | d[i + 2] << 8;
        const uint8_t *b = d + i + 4;
        if (i + 4 + size > n) break;
        if (type == 1 || type == 2)             /* 4 bits a pixel, left pixel in the low half */
            for (int k = 0; k < size; k++) {
                int t = (type == 2 ? 256 : 0) + k / 32, p = k % 32 * 2;
                sheet[t][p] = b[k] & 15; sheet[t][p + 1] = b[k] >> 4;
            }
        if (type == 12 && size >= 48) {
            for (int c = 0; c < 16; c++) pal[c] = (uint32_t)b[c * 3] << 16 | b[c * 3 + 1] << 8 | b[c * 3 + 2];
            palette = true;
        }
        i += 4 + size;
    }
    return palette;
}

/* ---------- TIC-80 style drawing ---------- */
static Image *cv;
static float U, OX, OY;                 /* TV pixels per cartridge pixel, and where 0,0 lands */
static double T0;
static int sx(float x) { return (int)lroundf(OX + x * U); }
static int sy(float y) { return (int)lroundf(OY + y * U); }
static double tic_time(void) { return (now() - T0) * 1000; }

static void cls(int c) { fill_rect(cv, 0, 0, cv->w, cv->h, pal[c], 1); }
static void rect(float x, float y, float w, float h, int c) { fill_rect(cv, sx(x), sy(y), sx(x + w) - sx(x), sy(y + h) - sy(y), pal[c], 1); }
static void rectb(float x, float y, float w, float h, int c) {
    int t = (int)lroundf(U);
    int x0 = sx(x), y0 = sy(y), x1 = sx(x + w), y1 = sy(y + h);
    fill_rect(cv, x0, y0, x1 - x0, t, pal[c], 1); fill_rect(cv, x0, y1 - t, x1 - x0, t, pal[c], 1);
    fill_rect(cv, x0, y0, t, y1 - y0, pal[c], 1); fill_rect(cv, x1 - t, y0, t, y1 - y0, pal[c], 1);
}
static void circ(float x, float y, float r, int c) {          /* TIC-80 circles cover r pixels each side */
    float R = (r + .5f) * U, X = OX + (x + .5f) * U, Y = OY + (y + .5f) * U;
    round_rect(cv, X - R, Y - R, 2 * R, 2 * R, R, pal[c], 1);
}
static void circb(float x, float y, float r, int c) {
    float R = (r + .5f) * U, X = OX + (x + .5f) * U, Y = OY + (y + .5f) * U, w = U;
    for (int j = (int)(Y - R - 1); j <= Y + R + 1; j++)
        for (int i = (int)(X - R - 1); i <= X + R + 1; i++) {
            if (i < 0 || j < 0 || i >= cv->w || j >= cv->h) continue;
            float dx = i + .5f - X, dy = j + .5f - Y, d = sqrtf(dx * dx + dy * dy), a = fminf(R - d, d - (R - w)) + .5f;
            if (a > 0) { uint32_t *p = &cv->px[(size_t)j * cv->w + i]; *p = mix(*p, pal[c], a > 1 ? 1 : a); }
        }
}
/* spr(id, x, y, colorkey, scale, w, h): pixel art stays crisp, pixel for pixel */
static void spr(int id, float x, float y, int key, int scale, int w, int h) {
    for (int ty = 0; ty < h; ty++)
        for (int tx = 0; tx < w; tx++) {
            const uint8_t *s = sheet[(id + ty * 16 + tx) & 511];
            for (int p = 0; p < 64; p++) {
                if (s[p] == key) continue;
                float px0 = x + (tx * 8 + p % 8) * scale, py0 = y + (ty * 8 + p / 8) * scale;
                fill_rect(cv, sx(px0), sy(py0), sx(px0 + scale) - sx(px0), sy(py0 + scale) - sy(py0), pal[s[p]], 1);
            }
        }
}
/* print(text, x, y, colour): returns the width in cartridge pixels, like TIC-80's */
static float print_at(const char *s, float x, float y, int c, float size, bool bold) {
    int z = (int)lroundf(size * U);
    int w = text_width(bold ? BOLD : REGULAR, z, s);
    if (c >= 0) draw_text(cv, bold ? BOLD : REGULAR, z, sx(x), sy(y) + (int)lroundf(size * .78f * U), s, pal[c], 1, 0);
    return w / U;
}
static float print(const char *s, float x, float y, int c) { return print_at(s, x, y, c, 7, false); }
static float centre_print(const char *s, float x, float y, int c) { return print(s, x - print(s, 0, 0, -1) / 2, y - 3.5f, c); }

/* ---------- controllers ---------- */
enum { UP, DOWN, LEFT, RIGHT, A, B, START };
/* Every press is queued in order, so two quick presses in one frame both count. */
static struct { int dev, button; } queue[256];
static int queued;

static void on_press(Dev *d, int button) {
    if (queued < 256) queue[queued++] = (typeof(queue[0])){ d->num, button };
}
static void read_controllers(int timeout) {
    static double next;
    if (now() >= next) { scan(); next = now() + 1; }
    struct pollfd pf[MAX_DEV];
    int n = ndevs;
    for (int i = 0; i < n; i++) pf[i] = (struct pollfd){ .fd = devs[i].fd, .events = POLLIN };
    if (poll(pf, n, timeout) <= 0) return;
    for (int i = n - 1; i >= 0; i--) {
        if (!pf[i].revents) continue;
        Dev *d = &devs[i];
        struct input_event ev[64];
        ssize_t got;
        while ((got = read(d->fd, ev, sizeof ev)) > 0)
            for (size_t k = 0; k < got / sizeof *ev; k++) {
                unsigned before = d->keys | d->hat | d->stick;
                int c = ev[k].code, v = ev[k].value;
                if (ev[k].type == EV_KEY) { unsigned m = map_key(d, c); if (v == 1) d->keys |= m; else if (!v) d->keys &= ~m; }
                else if (ev[k].type == EV_ABS && d->pad) {
                    if (c == ABS_X) d->stick = axis(d->stick, &d->ax[0], v, IN_LEFT, IN_RIGHT);
                    else if (c == ABS_Y) d->stick = axis(d->stick, &d->ax[1], v, IN_UP, IN_DOWN);
                    else if (c == ABS_HAT0X) d->hat = (d->hat & ~(IN_LEFT | IN_RIGHT)) | (v < 0 ? IN_LEFT : v > 0 ? IN_RIGHT : 0);
                    else if (c == ABS_HAT0Y) d->hat = (d->hat & ~(IN_UP | IN_DOWN)) | (v < 0 ? IN_UP : v > 0 ? IN_DOWN : 0);
                }
                unsigned now_held = d->keys | d->hat | d->stick, p = now_held & ~before;
                static const unsigned bits[] = { IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT, IN_A, IN_B, IN_START };
                for (int b = 0; b < 7; b++) if (p & bits[b] && !(b == START && now_held & IN_SELECT)) on_press(d, b);
            }
        if (got < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        close(d->fd);
        devs[i] = devs[--ndevs];
    }
}
static bool dev_present(int num) { for (int i = 0; i < ndevs; i++) if (devs[i].num == num) return true; return false; }

/* ---------- the game (names follow the Lua original) ---------- */
typedef struct { int x, y; } XY;
typedef struct { XY cursor; int dev; } Player;   /* dev -1: any controller */
static Player player[2];
static int owner[3][3][3][3];           /* [square y][square x][y][x]: 0 empty, 1 or 2 */
static XY selected = { -1, -1 };
static int turn, mode = -1, winner, menu_sel, pause_sel;
static bool two_controllers, paused, quit;
enum { MENU = -1, CNTRLS = 0, GAME = 1, HOWTO = 2, OVER = 3 };
enum { S_MOVE, S_SQUARE, S_PLACE1, S_PLACE2, S_WIN, S_BOOM, S_NOPE };
static const char *const sounds[] = { "move", "square", "place-1", "place-2", "win", "boom", "nope" };

static bool has_win(int p, XY L) {
    int (*s)[3] = owner[L.y][L.x];
    for (int i = 0; i < 3; i++)
        if ((s[i][0] == p && s[i][1] == p && s[i][2] == p) || (s[0][i] == p && s[1][i] == p && s[2][i] == p)) return true;
    return (s[0][0] == p && s[1][1] == p && s[2][2] == p) || (s[0][2] == p && s[1][1] == p && s[2][0] == p);
}
static bool is_tied(XY L) { int n = 0; for (int i = 0; i < 9; i++) n += owner[L.y][L.x][i / 3][i % 3] != 0; return n == 9; }
static bool closed(XY L) { return has_win(1, L) || has_win(2, L) || is_tied(L); }
static int square_owner(int x, int y) { XY L = { x, y }; return has_win(1, L) ? 1 : has_win(2, L) ? 2 : 0; }

/* New: three big squares in a row wins the game. */
static int game_winner(void) {
    for (int p = 1; p <= 2; p++) {
        int g[3][3];
        for (int i = 0; i < 9; i++) g[i / 3][i % 3] = square_owner(i % 3, i / 3) == p;
        for (int i = 0; i < 3; i++) if ((g[i][0] && g[i][1] && g[i][2]) || (g[0][i] && g[1][i] && g[2][i])) return p;
        if ((g[0][0] && g[1][1] && g[2][2]) || (g[0][2] && g[1][1] && g[2][0])) return p;
    }
    for (int i = 0; i < 9; i++) if (!closed((XY){ i % 3, i / 3 })) return 0;
    return 3;                                        /* nowhere left to play: a draw */
}

static void new_game(void) {
    memset(owner, 0, sizeof owner);
    selected = (XY){ -1, -1 };
    turn = winner = 0;
    player[0].cursor = player[1].cursor = (XY){ 0, 0 };
    paused = false;
}

static void move_cursor(Player *p, unsigned b, int max_x, int max_y) {
    XY old = p->cursor;
    if (b & 1u << UP && p->cursor.y > 0) p->cursor.y--;
    if (b & 1u << DOWN && p->cursor.y < max_y) p->cursor.y++;
    if (b & 1u << LEFT && p->cursor.x > 0) p->cursor.x--;
    if (b & 1u << RIGHT && p->cursor.x < max_x) p->cursor.x++;
    if (old.x != p->cursor.x || old.y != p->cursor.y) sound_play(S_MOVE, .4f);
}

/* Which player a controller speaks for right now; -1 if neither. */
static int whose(int dev) {
    if (!two_controllers) return turn;
    for (int i = 0; i < 2; i++) if (player[i].dev == dev) return i;
    for (int i = 0; i < 2; i++)                      /* the second controller to press claims player 2; */
        if (player[i].dev < 0 || !dev_present(player[i].dev)) { player[i].dev = dev; return i; }   /* or a replacement */
    return -1;
}

static void play(int who, unsigned b) {
    Player *p = &player[who];
    move_cursor(p, b, 2, 2);
    if (!two_controllers) player[!who].cursor = p->cursor;  /* one controller: one cursor */
    if (!(b & 1u << A) || who != turn) return;
    XY c = p->cursor;
    if (selected.x == -1) {                          /* choose a square */
        if (closed(c)) { sound_play(S_NOPE, .5f); return; }
        selected = c;
        sound_play(S_SQUARE, .5f);
        return;
    }
    if (owner[selected.y][selected.x][c.y][c.x]) { sound_play(S_NOPE, .5f); return; }
    int before = square_owner(selected.x, selected.y);
    owner[selected.y][selected.x][c.y][c.x] = turn + 1;
    sound_play(turn ? S_PLACE2 : S_PLACE1, .6f);
    if (!before && square_owner(selected.x, selected.y)) sound_play(S_SQUARE, .7f);
    turn = !turn;
    /* where you played sends the other player to that square, unless it is decided */
    selected = closed(c) ? (XY){ -1, -1 } : c;
    if ((winner = game_winner())) {
        mode = OVER;
        sound_play(S_BOOM, 1.4f);
        if (winner < 3) sound_play(S_WIN, .8f);
    }
}

/* ---------- screens ---------- */
static bool button(const char *msg, float x, float y, bool on, float w, float h) {
    int c = on ? 15 : 3;
    if (msg[0]) centre_print(msg, x, y, c);
    rectb(x - w / 2, y - h / 2, w, h, c);
    return on;
}

/* Button hints. On the board they stack in the left margin, clear of the dots. */
static void hints_at(const char *const *pairs, int n, bool stacked) {
    float x = 6, top = 121.5f - (n - 1) * 17;
    for (int i = 0; i < n; i++) {
        if (stacked) { float y = top + i * 17; float w = print_at(pairs[2 * i], 0, 0, -1, 5.5f, true);
            round_rect(cv, sx(4), sy(y - .5f), (w + 4) * U, 7 * U, 3.5f * U, pal[15], .35f);
            print_at(pairs[2 * i], 6, y, 15, 5.5f, true);
            print_at(pairs[2 * i + 1], 6, y + 7.5f, 15, 5.5f, false);
            continue; }
        float w = print_at(pairs[2 * i], 0, 0, -1, 5.5f, true);
        round_rect(cv, sx(x - 2), sy(128.5f), (w + 4) * U, 7 * U, 3.5f * U, pal[15], .35f);
        print_at(pairs[2 * i], x, 129, 15, 5.5f, true);
        x += w + 4 + print_at(pairs[2 * i + 1], x + w + 4, 129, 15, 5.5f, false) + 8;
    }
}
static void hints(const char *const *pairs, int n) { hints_at(pairs, n, false); }

static void draw_menu(void) {
    cls(10);
    spr(0, 30, 6, 0, 3, 4, 2);                       /* TEN */
    spr(80, 30, 56, 0, 1, 11, 1);                    /* REMASTERED */
    spr(96, 240 - 88, 125, 0, 1, 11, 1);             /* credits */
    static const char *items[] = { "Play!", "How to Play", "Quit" };
    for (int i = 0; i < 3; i++) button(items[i], 76, 76 + i * 18, menu_sel == i, 80, 15);
    rect(140, 25, 100, 100, 10);
    spr(32 + 3 * ((int)floor(tic_time() / 4000) % 4), 170 - 30, 65 - 40, 0, 4, 3, 3);
}

static void draw_cntrls(void) {
    cls(0);
    centre_print("Select Game Mode.", 120, 4, 15);
    print("Two Players", 40, 26, 15); print("One Controller", 32, 104, 15);
    print("Two Players", 155, 26, 15); print("Two Controllers", 143, 104, 15);
    button("", 60, 70, menu_sel == 0, 100, 60);
    spr(256, 20, 50, 11, 1, 10, 5);
    button("", 175, 70, menu_sel == 1, 100, 60);
    spr(256, 130, 50, 11, 1, 10, 5);
    spr(256, 140, 58, 11, 1, 10, 5);
    int pads = input_pads();
    if (menu_sel == 1 && pads < 2) centre_print("Connect a second controller", 175, 116, 6);
}

static void draw_howto(void) {
    cls(10);
    rect(0, 0, 240, 12, 2);
    centre_print("How to Play", 120, 6, 15);
    static const char *text =
        "The board is nine small games of tic-tac-toe. Get three in a row in a small game to win that square.\n"
        "Where you play inside a square sends your opponent to the matching square of the big board. "
        "If that square is already decided, they may choose any square.\n"
        "Win three squares in a row to win the game.";
    draw_wrapped(cv, REGULAR, (int)lroundf(6.2f * U), sx(10), sy(24), (int)lroundf(9 * U), (int)(150 * U), 12, text, pal[3], 1);
    spr(32 + 3 * ((int)floor(tic_time() / 2000) % 4), 172, 30, 0, 2, 3, 3);
    const char *h[] = { "A", "Back" };
    hints(h, 1);
}

static float L, L0, l, lyo, lxo;
static float gx(int lx, int x) { return L0 + L * lx + lxo + l * x; }
static float gy(int ly, int y) { return L * ly + lyo + l * y; }

static void draw_game(void) {
    cls(10);
    rect(0, 0, 240, 8, 2);
    char msg[80];
    Player *p = &player[turn];
    if (mode == OVER) snprintf(msg, sizeof msg, winner == 3 ? "It's a draw!" : "Player %d wins!", winner);
    else snprintf(msg, sizeof msg, "Player %d %s", turn + 1, selected.x == -1 ? "choose a square." : "make a move.");
    float w = print(msg, 0, 0, -1), x0 = 120 - w / 2;
    if (mode == OVER && winner == 3) print(msg, x0, 0, 15);
    else {                                           /* "Player N" in that player's colour */
        int who = mode == OVER ? winner - 1 : turn;
        char head[16];
        snprintf(head, sizeof head, "Player %d", who + 1);
        float hw = print(head, x0, 0, who ? 8 : 9);
        print(msg + strlen(head), x0 + hw, 0, 15);
    }

    L = 136 / 3.0f * .95f; L0 = 240 / 2.0f - 3 * L / 2; l = L / 3 * .85f; lyo = 3 * l / 2; lxo = l / 2;
    for (int i = 0; i < 81; i++) circ(gx(i % 3, i / 3 % 3), gy(i / 9 % 3, i / 27), 4, 3);

    XY sel = selected.x == -1 ? p->cursor : selected;
    if (mode != OVER) for (int i = 0; i < 9; i++) circ(gx(sel.x, i % 3), gy(sel.y, i / 3), 4, 15);

    bool choosing = selected.x == -1 && mode != OVER;
    for (int i = 0; i < 81; i++) {
        int lx = i % 3, ly = i / 3 % 3, x = i / 9 % 3, y = i / 27, o = owner[ly][lx][y][x];
        bool tied_here = choosing && is_tied((XY){ lx, ly }) && p->cursor.x == lx && p->cursor.y == ly;
        if (o == 1) { circ(gx(lx, x), gy(ly, y), 4, 9); if (tied_here) circb(gx(lx, x), gy(ly, y), 4, 6); }
        if (o == 2) { rect(gx(lx, x) - 4, gy(ly, y) - 4, 9, 9, 8); if (tied_here) rectb(gx(lx, x) - 4, gy(ly, y) - 4, 9, 9, 6); }
    }
    for (int lx = 0; lx < 3; lx++)
        for (int ly = 0; ly < 3; ly++) {
            int o = square_owner(lx, ly);
            if (!o) continue;
            bool here = choosing && p->cursor.x == lx && p->cursor.y == ly;
            float bx = L0 + L * lx + lxo - L / 8, by = L * ly + lyo - L / 8;
            rect(bx, by, L * .9f, L * .9f, 10);
            if (o == 1) { circ(L0 + L * lx + lxo + L / 4, L * ly + lyo + L / 4, L / 2 * .8f, 9); if (here) circb(L0 + L * lx + lxo + L / 4, L * ly + lyo + L / 4, L / 2 * .8f, 6); }
            else { rect(bx, by, L * .8f, L * .8f, 8); if (here) rectb(bx, by, L * .8f, L * .8f, 6); }
        }
    if (selected.x != -1 && mode != OVER) {          /* the move being lined up */
        XY c = p->cursor;
        int bad = owner[selected.y][selected.x][c.y][c.x] ? 6 : turn ? 8 : 9;
        if (turn == 0) circb(gx(selected.x, c.x), gy(selected.y, c.y), 4, bad);
        else rectb(gx(selected.x, c.x) - 4, gy(selected.y, c.y) - 4, 9, 9, bad);
    }
    if (mode == OVER) { const char *h[] = { "A", "Play again", "B", "Menu" }; hints_at(h, 2, true); }
    else if (two_controllers && player[1].dev < 0 && turn == 1) {
        const char *h[] = { "Player 2", "press A" }; hints_at(h, 1, true);
    } else { const char *h[] = { "Start", "Pause" }; hints_at(h, 1, true); }

    if (paused) {
        fill_rect(cv, 0, 0, cv->w, cv->h, pal[0], .6f);
        rect(70, 34, 100, 68, 0);
        rectb(70, 34, 100, 68, 15);
        static const char *items[] = { "Resume", "New game", "Main menu" };
        for (int i = 0; i < 3; i++) button(items[i], 120, 50 + i * 18, pause_sel == i, 80, 14);
    }
}

static void handle(int dev, unsigned b) {
    if (mode == MENU) {
        int old = menu_sel;
        if (b & 1u << UP && menu_sel > 0) menu_sel--;
        if (b & 1u << DOWN && menu_sel < 2) menu_sel++;
        if (old != menu_sel) sound_play(S_MOVE, .4f);
        if (b & (1u << A | 1u << START)) {
            sound_play(S_SQUARE, .5f);
            if (menu_sel == 0) { mode = CNTRLS; menu_sel = input_pads() > 1; }
            else if (menu_sel == 1) mode = HOWTO;
            else quit = true;
        }
    } else if (mode == HOWTO) {
        if (b & (1u << A | 1u << B | 1u << START)) mode = MENU;
    } else if (mode == CNTRLS) {
        int old = menu_sel;
        if (b & 1u << LEFT) menu_sel = 0;
        if (b & 1u << RIGHT) menu_sel = 1;
        if (old != menu_sel) sound_play(S_MOVE, .4f);
        if (b & 1u << B) { mode = MENU; menu_sel = 0; }
        else if (b & (1u << A | 1u << START)) {
            if (menu_sel == 1 && input_pads() < 2) { sound_play(S_NOPE, .5f); return; }
            two_controllers = menu_sel == 1;
            player[0].dev = two_controllers ? dev : -1;
            player[1].dev = -1;
            new_game();
            mode = GAME;
            sound_play(S_SQUARE, .5f);
        }
    } else if (mode == OVER) {
        if (b & 1u << A) { new_game(); mode = GAME; }
        else if (b & 1u << B) { mode = MENU; menu_sel = 0; }
    } else if (paused) {
        int old = pause_sel;
        if (b & 1u << UP && pause_sel > 0) pause_sel--;
        if (b & 1u << DOWN && pause_sel < 2) pause_sel++;
        if (old != pause_sel) sound_play(S_MOVE, .4f);
        if (b & (1u << B | 1u << START)) paused = false;
        else if (b & 1u << A) {
            paused = false;
            if (pause_sel == 1) new_game();
            else if (pause_sel == 2) { mode = MENU; menu_sel = 0; }
        }
    } else {
        if (b & 1u << START) { paused = true; pause_sel = 0; return; }
        int who = whose(dev);
        if (who >= 0) play(who, b);
    }
}

static void layout(Image *c) {
    cv = c;
    U = fminf(c->w / 240.0f, c->h / 136.0f);
    OX = (c->w - 240 * U) / 2; OY = (c->h - 136 * U) / 2;
}
static void paint(Image *c) {
    layout(c);
    if (OX > 0 || OY > 0) fill_rect(c, 0, 0, c->w, c->h, pal[0], 1);
    if (mode == MENU) draw_menu();
    else if (mode == CNTRLS) draw_cntrls();
    else if (mode == HOWTO) draw_howto();
    else draw_game();
}

int main(int argc, char **argv) {
    if (!load_cart("ten.tic")) { fprintf(stderr, "ten.tic is missing or damaged\n"); return 1; }
    draw_init();
    T0 = now();
    if (argc == 3 && !strcmp(argv[1], "--screenshot")) {   /* used to make the cover picture */
        Image c = { 1920, 1080, calloc(1920 * 1080, 4) };
        paint(&c);
        FILE *f = fopen(argv[2], "wb");
        if (!f) return 1;
        fprintf(f, "P6\n1920 1080\n255\n");
        for (int i = 0; i < 1920 * 1080; i++) { fputc(c.px[i] >> 16, f); fputc(c.px[i] >> 8, f); fputc(c.px[i], f); }
        return fclose(f) != 0;
    }
    sound_start(sounds, sizeof sounds / sizeof *sounds);
    double next_check = 0, next_open = 0, give_up = now() + 30;
    while (!quit) {
        read_controllers(16);
        for (int i = 0; i < queued; i++) handle(queue[i].dev, 1u << queue[i].button);
        queued = 0;
        double t = now();
        if (t >= next_check) { next_check = t + 1; if (display_is_open() && !display_check()) display_close(); }
        if (!display_is_open()) {
            if (t >= next_open) {
                next_open = t + 1;
                if (display_open()) give_up = 1e18;
                else if (t > give_up) { fprintf(stderr, "No screen is available.\n"); return 1; }
            }
            continue;
        }
        paint(display_canvas());
        display_present();
    }
    display_close();
    return 0;
}
