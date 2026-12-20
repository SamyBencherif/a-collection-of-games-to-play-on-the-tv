/* Gomoku: five in a row on a 15 x 15 board, against the computer or a friend. */
#include "input.c"                      /* the launcher's gamepad code: any controller (or keyboard) plays */
#include "sound.h"
#include <math.h>
#include <signal.h>
#include <stdlib.h>

enum { N = 15, CELLS = N * N, BLACK = 1, WHITE = 2, DRAWN = 3 };
enum { TITLE, GAME, PAUSE };
enum { VS_COMPUTER, VS_FRIEND };
enum { EASY, NORMAL, HARD };
enum { BG = 0x161a1f, CARD = 0x23282f, INK = 0xf4f1ea, DIM = 0xa9adb3, AMBER = 0xffc94d,
       WOOD = 0xdcad62, GRID = 0x553a1a, STONE_B = 0x1c1d21, STONE_W = 0xf3f1ec, MARK = 0xe0453a };
enum { S_PLACE, S_MOVE, S_UNDO, S_WIN, S_LOSE, S_NOPE };
static const char *const sound_names[] = { "place", "move", "undo", "win", "lose", "nope" };
static const char *const level_name[] = { "Easy", "Normal", "Hard" };
static const char *const level_note[] = { "Makes mistakes. Good for learning the game.",
                                          "Blocks your lines and builds its own.",
                                          "Thinks several moves ahead." };

/* ---------- the board, kept as every row of five cells ("window") with its stone counts ---------- */
enum { NWIN = 572 };
static int win_cell[NWIN][5];
static int cell_win[CELLS][20], cell_nwin[CELLS];
static int cnt[NWIN][3];                /* stones of each colour in each window */
static int total;                       /* how good the board is for black, minus for white */
static int fours[3];                    /* windows where a colour needs one more stone, unblocked */
static int8_t bd[CELLS];
static int stones;
static const int WT[5] = { 0, 1, 12, 120, 2000 };

static void windows_init(void) {
    static const int dx[4] = { 1, 0, 1, -1 }, dy[4] = { 0, 1, 1, 1 };
    int n = 0;
    for (int y = 0; y < N; y++)
        for (int x = 0; x < N; x++)
            for (int d = 0; d < 4; d++) {
                int ex = x + 4 * dx[d], ey = y + 4 * dy[d];
                if (ex < 0 || ex >= N || ey >= N) continue;
                for (int k = 0; k < 5; k++) {
                    int c = (y + k * dy[d]) * N + x + k * dx[d];
                    win_cell[n][k] = c;
                    cell_win[c][cell_nwin[c]++] = n;
                }
                n++;
            }
}

static int wval(const int *k) { return !k[WHITE] && k[BLACK] < 5 ? WT[k[BLACK]] : !k[BLACK] && k[WHITE] < 5 ? -WT[k[WHITE]] : 0; }
static int is4(const int *k, int p) { return k[p] == 4 && !k[3 - p]; }

static int put(int c, int p) {          /* returns the window that makes five, or -1 */
    int five = -1;
    bd[c] = p; stones++;
    for (int i = 0; i < cell_nwin[c]; i++) {
        int w = cell_win[c][i], *k = cnt[w];
        total -= wval(k); fours[BLACK] -= is4(k, BLACK); fours[WHITE] -= is4(k, WHITE);
        k[p]++;
        total += wval(k); fours[BLACK] += is4(k, BLACK); fours[WHITE] += is4(k, WHITE);
        if (k[p] == 5) five = w;
    }
    return five;
}
static void take(int c) {
    int p = bd[c];
    for (int i = 0; i < cell_nwin[c]; i++) {
        int w = cell_win[c][i], *k = cnt[w];
        total -= wval(k); fours[BLACK] -= is4(k, BLACK); fours[WHITE] -= is4(k, WHITE);
        k[p]--;
        total += wval(k); fours[BLACK] += is4(k, BLACK); fours[WHITE] += is4(k, WHITE);
    }
    bd[c] = 0; stones--;
}
static void clear_board(void) {
    memset(bd, 0, sizeof bd); memset(cnt, 0, sizeof cnt); memset(fours, 0, sizeof fours);
    total = stones = 0;
}

/* ---------- the computer ---------- */
enum { WIN = 10000000, INF = 1 << 30, MAXW = 16 };
static int width;                       /* moves looked at in each position */

/* How much a stone here helps p: lines it extends plus the other side's lines it blocks */
static int gain(int c, int p) {
    int o = 3 - p, g = 0;
    for (int i = 0; i < cell_nwin[c]; i++) {
        const int *k = cnt[cell_win[c][i]];
        if (!k[o]) g += k[p] == 4 ? 1000000 : WT[k[p] + 1] - WT[k[p]];
        else if (!k[p]) g += k[o] == 4 ? 500000 : WT[k[o]];
    }
    return g;
}
static bool near(int c) {
    int x = c % N, y = c / N;
    for (int j = y - 2; j <= y + 2; j++)
        for (int i = x - 2; i <= x + 2; i++)
            if (i >= 0 && j >= 0 && i < N && j < N && bd[j * N + i]) return true;
    return false;
}
/* The cells that complete a four of colour p */
static int completing(int p, int *out, int max) {
    int n = 0;
    for (int w = 0; w < NWIN && n < max; w++) {
        if (!is4(cnt[w], p)) continue;
        for (int k = 0; k < 5; k++) {
            int c = win_cell[w][k];
            bool dup = bd[c] != 0;
            for (int j = 0; j < n && !dup; j++) dup = out[j] == c;
            if (!dup) out[n++] = c;
        }
    }
    return n;
}
/* The most promising moves for p, best first. A four of the other side must be blocked. */
static int candidates(int p, int *out, int max, bool forced) {
    if (!stones) { out[0] = CELLS / 2; return 1; }
    if (forced && fours[3 - p]) return completing(3 - p, out, max);
    int sc[MAXW], n = 0;
    for (int c = 0; c < CELLS; c++) {
        if (bd[c] || !near(c)) continue;
        int s = gain(c, p) * 4 + (rand() & 3), at = n < max ? n++ : max;
        if (at == max && s <= sc[max - 1]) continue;
        if (at == max) at = max - 1;
        while (at > 0 && sc[at - 1] < s) { sc[at] = sc[at - 1]; out[at] = out[at - 1]; at--; }
        sc[at] = s; out[at] = c;
    }
    return n;
}
static int search(int p, int depth, int alpha, int beta, int ply) {
    int o = 3 - p, cand[MAXW];
    if (fours[p]) return WIN - ply;     /* p completes five next */
    /* A four that must be answered is followed a little further, past the usual depth */
    if (depth <= 0 && (!fours[o] || depth < -6)) return p == BLACK ? total : -total;
    int n = candidates(p, cand, width, true), best = -INF;
    if (!n) return fours[o] ? -(WIN - ply - 1) : 0;
    for (int i = 0; i < n; i++) {
        put(cand[i], p);
        int v = -search(o, depth - 1, -beta, -alpha, ply + 1);
        take(cand[i]);
        if (v > best) best = v;
        if (v > alpha) alpha = v;
        if (alpha >= beta) break;
    }
    return best;
}
static int computer_move(int p, int level) {
    int o = 3 - p, cand[MAXW], n;
    if (fours[p]) { completing(p, cand, 1); return cand[0]; }
    if (level == EASY) {                /* one of its three favourite moves; sometimes misses a four */
        n = candidates(p, cand, 3, rand() % 4 != 0);
        int r = rand() % 100;
        return cand[r < 60 || n < 2 ? 0 : r < 85 || n < 3 ? 1 : 2];
    }
    int depth = level == HARD ? 6 : 2, best = -1, bv = -INF;    /* even: ends on a reply, which judges fairer */
    width = level == HARD ? 12 : 9;
    n = candidates(p, cand, width, true);
    for (int i = 0; i < n; i++) {
        put(cand[i], p);
        int v = -search(o, depth - 1, -INF, bv == -INF ? INF : -bv + 1, 1);
        take(cand[i]);
        if (v > bv) { bv = v; best = cand[i]; }
    }
    return best >= 0 ? best : cand[0];
}

/* ---------- game state ---------- */
static int mode, level = NORMAL, state = TITLE, menu_sel, pause_sel;
static int first = BLACK;               /* colour of player 1 (or you) this game; swaps every game */
static int turn = BLACK, winner, line[5], score[2];
static int moves[CELLS], nmoves, cur = CELLS / 2;
static double placed_at, think_at, over_at, toast_until;
static char toast[120];
static bool dirty = true;
static volatile sig_atomic_t quit;

static void on_term(int s) { (void)s; quit = 1; }
static void say(const char *s) { snprintf(toast, sizeof toast, "%s", s); toast_until = now() + 2.2; dirty = true; }
static int person(int colour) { return colour == first ? 0 : 1; }       /* 0 = player 1 / you */
static bool computer_turn(void) { return mode == VS_COMPUTER && !winner && person(turn) == 1; }

static void new_game(bool swap) {
    if (swap) first = 3 - first;
    clear_board();
    nmoves = 0; turn = BLACK; winner = 0;
    cur = CELLS / 2;
    state = GAME;
    if (computer_turn()) think_at = now() + 0.6;
    dirty = true;
}

static void play(int c) {
    int five = put(c, turn);
    moves[nmoves++] = c;
    placed_at = now();
    sound_play(S_PLACE, 0.8f);
    if (five >= 0) {
        winner = turn;
        memcpy(line, win_cell[five], sizeof line);
        score[person(turn)]++;
        sound_play(mode == VS_COMPUTER && person(turn) == 1 ? S_LOSE : S_WIN, 0.8f);
        over_at = now();
    } else if (stones == CELLS) {
        winner = DRAWN; over_at = now();
    } else {
        turn = 3 - turn;
        if (computer_turn()) think_at = now() + 0.45;
    }
    dirty = true;
}

static void undo(void) {
    /* Takes back moves until one of yours has gone, so against the computer its reply goes too */
    int n = nmoves;
    bool found = false;
    while (n > 0 && !found) {
        int colour = (n - 1) % 2 ? WHITE : BLACK;
        n--;
        found = mode == VS_FRIEND || person(colour) == 0;
    }
    if (!found) { say("Nothing to undo"); sound_play(S_NOPE, .6f); return; }
    if (winner && winner != DRAWN) score[person(winner)]--;
    while (nmoves > n) { cur = moves[--nmoves]; take(cur); }
    winner = 0;
    turn = nmoves % 2 ? WHITE : BLACK;
    if (computer_turn()) think_at = now() + 0.45;
    sound_play(S_UNDO, .6f);
    dirty = true;
}

/* ---------- drawing ---------- */
static Image *cv;
static float S;
static int OX, OY;
static int px(float v) { return (int)lroundf(v * S); }
static int X(float v) { return OX + px(v); }
static int Y(float v) { return OY + px(v); }

static void disc(float x, float y, float r, uint32_t rgb, float a) {
    round_rect(cv, OX + (x - r) * S, OY + (y - r) * S, 2 * r * S, 2 * r * S, r * S, rgb, a);
}
static void ring(float x, float y, float r, float width, uint32_t rgb, float alpha) {
    float cx = OX + x * S, cy = OY + y * S, R = r * S, wd = width * S;
    for (int j = (int)(cy - R - wd - 1); j <= cy + R + wd + 1; j++)
        for (int i = (int)(cx - R - wd - 1); i <= cx + R + wd + 1; i++) {
            if (i < 0 || j < 0 || i >= cv->w || j >= cv->h) continue;
            float dx = i + .5f - cx, dy = j + .5f - cy, a = wd / 2 + .5f - fabsf(sqrtf(dx * dx + dy * dy) - R);
            if (a > 0) { uint32_t *p = &cv->px[(size_t)j * cv->w + i]; *p = mix(*p, rgb, (a > 1 ? 1 : a) * alpha); }
        }
}
static void capsule(float x0, float y0, float x1, float y1, float r, uint32_t rgb, float alpha) {
    float ax = OX + x0 * S, ay = OY + y0 * S, bx = OX + x1 * S, by = OY + y1 * S, R = r * S;
    float dx = bx - ax, dy = by - ay, len = dx * dx + dy * dy;
    for (int j = (int)(fminf(ay, by) - R - 1); j <= fmaxf(ay, by) + R + 1; j++)
        for (int i = (int)(fminf(ax, bx) - R - 1); i <= fmaxf(ax, bx) + R + 1; i++) {
            if (i < 0 || j < 0 || i >= cv->w || j >= cv->h) continue;
            float qx = i + .5f - ax, qy = j + .5f - ay, t = len > 0 ? (qx * dx + qy * dy) / len : 0;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            float ex = qx - t * dx, ey = qy - t * dy, a = R + .5f - sqrtf(ex * ex + ey * ey);
            if (a > 0) { uint32_t *p = &cv->px[(size_t)j * cv->w + i]; *p = mix(*p, rgb, (a > 1 ? 1 : a) * alpha); }
        }
}
static void text(int font, float size, float x, float y, const char *s, uint32_t rgb, float a) {
    draw_text(cv, font, px(size), X(x), Y(y), s, rgb, a, 0);
}
static void centred(int font, float size, float x, float y, const char *s, uint32_t rgb, float a) {
    draw_text(cv, font, px(size), X(x) - text_width(font, px(size), s) / 2, Y(y), s, rgb, a, 0);
}
static float hint(float x, float y, const char *button, const char *what) {
    int z = px(26);
    float pad = 15, h = 44, w = text_width(BOLD, z, button) / S + 2 * pad;
    if (w < h) w = h;
    round_rect(cv, X(x), Y(y - h * .7f), px(w), px(h), px(h / 2), INK, .16f);
    draw_text(cv, BOLD, z, X(x + w / 2) - text_width(BOLD, z, button) / 2, Y(y), button, INK, 1, 0);
    x += w + 12;
    return x + draw_text(cv, REGULAR, z, X(x), Y(y), what, DIM, 1, 0) / S + 36;
}

static void stone(float x, float y, float r, int colour, float alpha) {
    if (alpha >= 1) disc(x + r * .08f, y + r * .12f, r * 1.02f, 0x000000, .28f);        /* shadow */
    if (colour == BLACK) {
        disc(x, y, r, STONE_B, alpha);
        disc(x - r * .3f, y - r * .32f, r * .38f, 0x5b5e66, .45f * alpha);
    } else {
        disc(x, y, r, 0xc9c6bf, alpha);
        disc(x - r * .04f, y - r * .05f, r * .92f, STONE_W, alpha);
    }
}

/* Draws board b with its top left at (x, y), side long. Returns the size of one square. */
typedef struct { float x, y, cell; } Geo;
static Geo board(const int8_t *b, float x, float y, float side, bool live) {
    Geo g = { x + side * .048f, y + side * .048f, side * (1 - .096f) / (N - 1) };
    double t = now();
    round_rect(cv, X(x), Y(y), px(side), px(side), px(side * .02f), WOOD, 1);
    for (int i = 0; i < 26; i++) {                  /* a little wood grain */
        float gy = y + side * (fmodf(i * 0.3819f, 1) * .96f + .02f);
        fill_rect(cv, X(x + side * .01f), Y(gy), px(side * .98f), px(1 + (i % 3)), i % 2 ? 0xc99a4f : 0xe6bb73, .35f);
    }
    for (int i = 0; i < N; i++) {
        float lw = i == 0 || i == N - 1 ? 3 : 2;
        fill_rect(cv, X(g.x - lw / 2), Y(g.y + i * g.cell - lw / 2), px((N - 1) * g.cell + lw), px(lw) > 0 ? px(lw) : 1, GRID, 1);
        fill_rect(cv, X(g.x + i * g.cell - lw / 2), Y(g.y - lw / 2), px(lw) > 0 ? px(lw) : 1, px((N - 1) * g.cell + lw), GRID, 1);
    }
    static const int star[5][2] = { { 3, 3 }, { 11, 3 }, { 7, 7 }, { 3, 11 }, { 11, 11 } };
    for (int i = 0; i < 5; i++) disc(g.x + star[i][0] * g.cell, g.y + star[i][1] * g.cell, g.cell * .09f, GRID, 1);
    int last = live && nmoves ? moves[nmoves - 1] : -1;
    for (int c = 0; c < CELLS; c++) {
        if (!b[c]) continue;
        float r = g.cell * .46f, sx = g.x + c % N * g.cell, sy = g.y + c / N * g.cell, e = (float)(t - placed_at);
        if (c == last && e < .14f) r *= 1 + .25f * (1 - e / .14f);          /* lands with a little bump */
        stone(sx, sy, r, b[c], 1);
        if (c == last && !winner) disc(sx, sy, g.cell * .1f, MARK, 1);
    }
    return g;
}

static void game_screen(double t) {
    char b[160];
    Geo g = board(bd, 100, 50, 980, true);
    if (winner && winner != DRAWN) {
        float k = fminf(1, (float)(t - over_at) / .35f);
        float x0 = g.x + line[0] % N * g.cell, y0 = g.y + line[0] / N * g.cell;
        float x1 = g.x + line[4] % N * g.cell, y1 = g.y + line[4] / N * g.cell;
        capsule(x0, y0, x0 + (x1 - x0) * k, y0 + (y1 - y0) * k, g.cell * .1f, AMBER, .95f);
        for (int i = 0; i < 5; i++) ring(g.x + line[i] % N * g.cell, g.y + line[i] / N * g.cell, g.cell * .47f, 5, AMBER, k);
    }
    bool human = !winner && !computer_turn() && state == GAME;
    if (human) {                                    /* the cursor */
        float cx = g.x + cur % N * g.cell, cy = g.y + cur / N * g.cell;
        if (human && !bd[cur]) stone(cx, cy, g.cell * .46f, turn, .45f);
        ring(cx, cy, g.cell * .56f, 10, 0x101216, .5f);
        ring(cx, cy, g.cell * .56f, 5, AMBER, 1);
    }

    /* side panel */
    float x = 1160, w = 660;
    text(BOLD, 60, x, 125, "Gomoku", INK, 1);
    text(REGULAR, 30, x, 175, "Five in a row wins", DIM, 1);
    const char *names[2] = { mode == VS_COMPUTER ? "You" : "Player 1", mode == VS_COMPUTER ? "Computer" : "Player 2" };
    for (int pl = 0; pl < 2; pl++) {
        int colour = pl == 0 ? first : 3 - first;
        float y = 230 + pl * 124;
        bool on = !winner && turn == colour, won = winner == colour;
        round_rect(cv, X(x), Y(y), px(w), px(106), px(18), won ? AMBER : CARD, 1);
        if (on) round_rect(cv, X(x), Y(y), px(10), px(106), px(5), AMBER, 1);
        stone(x + 62, y + 53, 30, colour, 1);
        if (colour == BLACK && !won) ring(x + 62, y + 53, 31, 2, 0x5b6068, 1);
        uint32_t ink = won ? BG : INK;
        text(BOLD, 36, x + 116, y + 50, names[pl], ink, 1);
        if (mode == VS_COMPUTER && pl == 1) snprintf(b, sizeof b, "%s, %s level", colour == BLACK ? "Black" : "White", level_name[level]);
        else snprintf(b, sizeof b, "%s%s", colour == BLACK ? "Black" : "White", colour == BLACK ? ", goes first" : "");
        text(REGULAR, 26, x + 116, y + 86, b, won ? BG : DIM, 1);
        snprintf(b, sizeof b, "%d", score[pl]);
        int z = px(54);
        draw_text(cv, BOLD, z, X(x + w - 34) - text_width(BOLD, z, b), Y(y + 72), b, ink, 1, 0);
    }
    const char *status, *sub = "";
    if (winner == DRAWN) { status = "A draw"; sub = "The board is full."; }
    else if (winner) {
        if (mode == VS_COMPUTER) status = person(winner) == 0 ? "You win!" : "The computer wins";
        else status = person(winner) == 0 ? "Player 1 wins!" : "Player 2 wins!";
        sub = mode == VS_COMPUTER && person(winner) == 1 ? "Press B to take back your last move and try again." : "Five in a row.";
    } else if (computer_turn()) { status = "Thinking..."; sub = ""; }
    else if (mode == VS_COMPUTER) { status = "Your turn"; sub = nmoves < 2 ? "Get five stones in a line: across, down or diagonal." : ""; }
    else { status = person(turn) == 0 ? "Player 1's turn" : "Player 2's turn"; sub = nmoves < 2 ? "Get five stones in a line: across, down or diagonal." : ""; }
    text(BOLD, winner ? 64 : 48, x, 560, status, winner ? AMBER : INK, 1);
    draw_wrapped(cv, REGULAR, px(30), X(x), Y(612), px(40), px(w), 2, sub, DIM, 1);

    float hy = 790;
    if (winner) {
        hint(x, hy, "A", "Play again");
        hint(x, hy + 66, "B", "Take back the last move");
    } else {
        hint(x, hy, "A", "Place a stone");
        hint(x, hy + 66, "B", "Undo");
    }
    hint(x, hy + 132, "Start", "Menu");
    if (!input_pads()) text(BOLD, 28, x, hy - 70, "Connect a controller to play", AMBER, 1);

    if (state == PAUSE) {
        static const char *items[] = { "Back to the game", "New game", "Main menu", "Quit" };
        fill_rect(cv, 0, 0, cv->w, cv->h, 0x0b0d10, .62f);
        float mw = 600, row = 88, mh = row * 4 + 48, mx = (1920 - mw) / 2, my = (1080 - mh) / 2;
        round_rect(cv, X(mx), Y(my), px(mw), px(mh), px(22), CARD, 1);
        for (int i = 0; i < 4; i++) {
            float ry = my + 24 + i * row;
            if (i == pause_sel) round_rect(cv, X(mx + 24), Y(ry + 5), px(mw - 48), px(row - 10), px(14), INK, 1);
            text(i == pause_sel ? BOLD : REGULAR, 34, mx + 56, ry + 56, items[i], i == pause_sel ? BG : INK, 1);
        }
    }
}

static int8_t demo[CELLS];
static void title_screen(void) {
    static const char *items[] = { "Play against the computer", "Play against a friend", NULL, "Quit" };
    char b[80];
    Geo g = board(demo, 120, 140, 800, false);
    capsule(g.x + 5 * g.cell, g.y + 4 * g.cell, g.x + 9 * g.cell, g.y + 8 * g.cell, g.cell * .1f, AMBER, .95f);
    float x = 1060, w = 740;
    text(BOLD, 120, x, 290, "Gomoku", INK, 1);
    text(REGULAR, 38, x, 352, "Get five stones in a row to win", DIM, 1);
    for (int i = 0; i < 4; i++) {
        float y = 420 + i * 96;
        bool on = i == menu_sel;
        if (i == 2) snprintf(b, sizeof b, "Computer:  %s  %s  %s", level > EASY ? "<" : " ", level_name[level], level < HARD ? ">" : " ");
        round_rect(cv, X(x), Y(y), px(w), px(80), px(16), on ? INK : CARD, 1);
        text(on ? BOLD : REGULAR, 36, x + 36, y + 53, i == 2 ? b : items[i], on ? BG : INK, 1);
    }
    text(REGULAR, 30, x, 830, level_note[level], DIM, 1);
    float hx = x, hy = 960;
    hx = hint(hx, hy, "Up / Down", "Choose");
    if (menu_sel == 2) hint(hx, hy, "Left / Right", "Change");
    else hint(hx, hy, "A", "Select");
    if (!input_pads()) text(BOLD, 30, x, 900, "Connect a controller to play", AMBER, 1);
}

static void paint(void) {
    double t = now();
    cv = display_canvas();
    S = fminf(cv->w / 1920.0f, cv->h / 1080.0f);
    OX = (int)((cv->w - 1920 * S) / 2); OY = (int)((cv->h - 1080 * S) / 2);
    fill_rect(cv, 0, 0, cv->w, cv->h, BG, 1);
    if (state == TITLE) title_screen(); else game_screen(t);
    if (t < toast_until) {
        int z = px(32), w = text_width(BOLD, z, toast) + px(64);
        round_rect(cv, X(590) - w / 2, Y(470), w, px(70), px(35), CARD, .96f);
        draw_text(cv, BOLD, z, X(590) - w / 2 + px(32), Y(516), toast, AMBER, 1, 0);
    }
    display_present();
}

/* ---------- buttons ---------- */
static void move_cursor(int dx, int dy) {
    int x = cur % N + dx, y = cur / N + dy;
    if (x < 0 || y < 0 || x >= N || y >= N) return;
    cur = y * N + x;
    sound_play(S_MOVE, .25f);
}

static void title_press(unsigned p) {
    if (p & IN_UP) menu_sel = (menu_sel + 3) % 4;
    if (p & IN_DOWN) menu_sel = (menu_sel + 1) % 4;
    if (p & (IN_UP | IN_DOWN)) sound_play(S_MOVE, .4f);
    if (menu_sel == 2 && p & (IN_LEFT | IN_RIGHT | IN_A)) {
        int l = level + (p & IN_LEFT ? -1 : 1);
        if (p & IN_A && l > HARD) l = EASY;
        if (l >= EASY && l <= HARD) { level = l; sound_play(S_MOVE, .4f); }
    } else if (p & IN_A) {
        if (menu_sel == 3) { quit = 1; return; }
        mode = menu_sel == 0 ? VS_COMPUTER : VS_FRIEND;
        score[0] = score[1] = 0;
        first = BLACK;
        new_game(false);
    } else if (p & IN_B || (p & IN_SELECT && !(input_held() & IN_START))) quit = 1;
}

static void game_press(unsigned p) {
    if (p & IN_START && !(input_held() & IN_SELECT)) { state = PAUSE; pause_sel = 0; return; }
    if (p & IN_B) { undo(); return; }
    if (winner) { if (p & IN_A) new_game(true); return; }
    if (computer_turn()) return;
    if (p & IN_A) {
        if (bd[cur]) { say("That point is taken"); sound_play(S_NOPE, .6f); }
        else play(cur);
    }
}

static void pause_press(unsigned p) {
    if (p & IN_UP) pause_sel = (pause_sel + 3) % 4;
    if (p & IN_DOWN) pause_sel = (pause_sel + 1) % 4;
    if (p & (IN_UP | IN_DOWN)) sound_play(S_MOVE, .4f);
    if (p & (IN_B | IN_START)) { state = GAME; if (computer_turn()) think_at = now() + .3; }
    else if (p & IN_A) {
        if (pause_sel == 0) { state = GAME; if (computer_turn()) think_at = now() + .3; }
        else if (pause_sel == 1) new_game(nmoves > 0);
        else if (pause_sel == 2) { state = TITLE; menu_sel = mode == VS_COMPUTER ? 0 : 1; }
        else quit = 1;
    }
}

/* Directions repeat while held, so the cursor can cross the board quickly */
static void directions(unsigned held, unsigned p, double t) {
    static const unsigned bit[4] = { IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT };
    static const int dx[4] = { 0, 0, -1, 1 }, dy[4] = { -1, 1, 0, 0 };
    static double next[4];
    for (int i = 0; i < 4; i++) {
        bool fire = false;
        if (p & bit[i]) { fire = true; next[i] = t + .3; }
        else if (held & bit[i] && t >= next[i]) { fire = true; next[i] = t + .07; }
        if (fire && state == GAME) { move_cursor(dx[i], dy[i]); dirty = true; }
    }
}

static void make_demo(void) {
    static const char *rows[] = {
        "...............", "...............", "...............", "......w........", ".....b.w.......",
        "......b.w......", "....wwbb.w.....", "......b.b......", ".....b.w.b.....", ".......w.......",
        "...............", "...............", "...............", "...............", "..............." };
    for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) demo[y * N + x] = rows[y][x] == 'b' ? BLACK : rows[y][x] == 'w' ? WHITE : 0;
}

#ifndef GOMOKU_NO_MAIN
int main(void) {
    struct sigaction sa = { .sa_handler = on_term };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    srand((unsigned)time(NULL));
    windows_init();
    make_demo();
    draw_init();
    sound_start(sound_names, sizeof sound_names / sizeof *sound_names);
    double next_check = 0, next_open = 0, give_up = now() + 30;
    while (!quit) {
        double t = now();
        bool animating = t - placed_at < .2 || (winner && t - over_at < .4) || t < toast_until + .1;
        unsigned held = input_held();
        input_poll(held & (IN_UP | IN_DOWN | IN_LEFT | IN_RIGHT) || animating ? 16 : 100);
        held = input_held();
        unsigned p = input_pressed();
        t = now();
        if (p) {
            dirty = true;
            if (state == TITLE) title_press(p);
            else if (state == GAME) game_press(p);
            else pause_press(p);
        }
        directions(held, p, t);
        if (state == GAME && computer_turn() && t >= think_at) {
            if (display_is_open()) paint();         /* show "Thinking..." while it works */
            play(computer_move(turn, level));
        }
        if (t >= next_check) {
            next_check = t + 1;
            if (display_is_open() && !display_check()) display_close();
        }
        if (!display_is_open()) {
            if (t >= next_open) {
                next_open = t + 1;
                if (display_open()) { dirty = true; give_up = 1e18; }
                else if (t > give_up) { fprintf(stderr, "No screen is available.\n"); return 1; }
            }
            if (!display_is_open()) continue;
        }
        if (dirty || animating) { dirty = false; paint(); }
    }
    display_close();
    return 0;
}
#endif
