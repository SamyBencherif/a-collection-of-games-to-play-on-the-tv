/* Red vs Blue: two teams, any number of controllers, most presses of A in ten seconds wins. */
#include "input.c"                      /* the launcher's gamepad detection; events are read from its devices here */
#include "sound.h"
#include <math.h>
#include <stdlib.h>

enum { RED, BLUE };
enum { LOBBY, COUNT, PLAY, RESULT };
enum { MAX_PLAYERS = 8, ROUND = 10, DRAW = 2 };
enum { WHITE = 0xffffff, DARK = 0x14181d, AMBER = 0xffd166 };
static const uint32_t team_rgb[2] = { 0xc9283e, 0x2360c4 };
static const char *team_name[2] = { "RED", "BLUE" };

enum { S_BOOM, S_JOIN, S_MOVE, S_BEEP, S_GO, S_RED, S_BLUE, S_TICK, S_WIN };
static const char *const sound_names[] = { "boom", "join", "move", "beep", "go", "press-red", "press-blue", "tick", "win" };

typedef struct {
    bool used, computer, gone;          /* gone = controller unplugged */
    int dev, number, team, button, score;
    double hit;                         /* time of the latest press, for the flash */
} Player;
static Player pl[MAX_PLAYERS + 1];      /* the extra place is the computer's */

static int state = LOBBY, wins[2], winner, beats;
static bool tie_break, quit, dirty = true;
static double t0, go_at, end_at, last_point[2], cpu_next;
static float split = 0.5f;              /* where red ends and blue begins */
static char toast[100];
static double toast_until;

static void say(const char *s) { snprintf(toast, sizeof toast, "%s", s); toast_until = now() + 2.5; dirty = true; }
static int members(int team) { int n = 0; for (int i = 0; i <= MAX_PLAYERS; i++) n += pl[i].used && pl[i].team == team; return n; }
static int humans(void) { int n = 0; for (int i = 0; i < MAX_PLAYERS; i++) n += pl[i].used; return n; }
static int total(int team) { int n = 0; for (int i = 0; i <= MAX_PLAYERS; i++) if (pl[i].used && pl[i].team == team) n += pl[i].score; return n; }
static Player *player_of(int dev) {
    for (int i = 0; i < MAX_PLAYERS; i++) if (pl[i].used && !pl[i].gone && pl[i].dev == dev) return &pl[i];
    return NULL;
}

static void start_round(void) {
    for (int i = 0; i < MAX_PLAYERS; i++) if (pl[i].gone) pl[i].used = false;
    if (!humans()) { state = LOBBY; say("Press A to join first"); return; }
    memset(&pl[MAX_PLAYERS], 0, sizeof *pl);
    for (int t = 0; t < 2; t++)
        if (!members(t)) pl[MAX_PLAYERS] = (Player){ .used = true, .computer = true, .team = t };
    for (int i = 0; i <= MAX_PLAYERS; i++) { pl[i].score = 0; pl[i].hit = 0; }
    last_point[0] = last_point[1] = 0;
    state = COUNT;
    t0 = now();
    beats = 0;
}

static void point(Player *p, double when) {
    p->score++;
    p->hit = now();
    last_point[p->team] = when;
    sound_play(p->team == RED ? S_RED : S_BLUE, 0.35f);
}

static void finish(void) {
    /* Uneven teams are compared by average; level scores go to whoever got there first */
    int r = total(RED) * members(BLUE), b = total(BLUE) * members(RED);
    tie_break = r == b && r > 0;
    if (r != b) winner = r > b ? RED : BLUE;
    else if (!r || last_point[RED] == last_point[BLUE]) { winner = DRAW; tie_break = false; }
    else winner = last_point[RED] < last_point[BLUE] ? RED : BLUE;
    if (winner != DRAW) wins[winner]++;
    state = RESULT;
    t0 = now();
    beats = 0;
    sound_play(S_BOOM, 1.6f);
}

/* Which way a button counts as "A". Plain pads only number their buttons, so there the
   button used to join becomes that player's button. */
static bool is_a(const Dev *d, int code) { return code == (d->swap_ab ? BTN_EAST : BTN_SOUTH) || (code >= BTN_TRIGGER && code <= BTN_TOP); }

static void join(Dev *d, int code) {
    int slot = -1, number = 1;
    for (int i = MAX_PLAYERS - 1; i >= 0; i--) if (!pl[i].used) slot = i;
    if (slot < 0) { say("The game is full"); return; }
    for (bool again = true; again;) {
        again = false;
        for (int i = 0; i < MAX_PLAYERS; i++) if (pl[i].used && pl[i].number == number) { number++; again = true; }
    }
    pl[slot] = (Player){ .used = true, .dev = d->num, .number = number, .team = members(RED) <= members(BLUE) ? RED : BLUE, .button = code, .hit = now() };
    sound_play(S_JOIN, 0.6f);
}

static void press(Dev *d, int code, double when) {
    Player *p = player_of(d->num);
    unsigned m = map_key(d, code);
    dirty = true;
    if (state == LOBBY) {
        if (p && code == p->button) { p->hit = now(); sound_play(p->team == RED ? S_RED : S_BLUE, 0.35f); }
        else if (!p && is_a(d, code)) join(d, code);
        else if (p && m == IN_B) { p->used = false; sound_play(S_MOVE, 0.5f); }
        else if (m == IN_START && !(d->keys & IN_SELECT)) start_round();
        else if (m == IN_SELECT && !(d->keys & IN_START)) quit = true;
    } else if (state == PLAY) {
        if (p && code == p->button && when >= go_at && when < end_at) point(p, when);
    } else if (state == RESULT && now() - t0 > 2) {  /* a pause, so mashing does not skip the result */
        if (m == IN_START && !(d->keys & IN_SELECT)) start_round();
        else if (m == IN_B) { state = LOBBY; split = 0.5f; pl[MAX_PLAYERS].used = false; }
    }
}

static void steer(Dev *d, unsigned before, unsigned after) {
    unsigned p = after & ~before;
    Player *who = player_of(d->num);
    if (state != LOBBY || !who || !(p & (IN_LEFT | IN_RIGHT))) return;
    int team = p & IN_LEFT ? RED : BLUE;
    if (who->team != team) { who->team = team; who->hit = now(); sound_play(S_MOVE, 0.5f); dirty = true; }
}

static void read_controllers(int timeout) {
    static double next;
    static uint64_t ready[4];                        /* event numbers already set up */
    if (now() >= next) {
        int had = ndevs;
        scan();
        next = now() + 1;
        if (ndevs != had) dirty = true;
        for (int i = 0; i < ndevs; i++)
            if (!HAS(ready, devs[i].num)) {
                int clock = CLOCK_MONOTONIC;         /* stamp presses with the clock the round is timed by */
                ioctl(devs[i].fd, EVIOCSCLOCKID, &clock);
                ready[devs[i].num / 64] |= 1ull << devs[i].num % 64;
            }
    }
    struct pollfd pf[MAX_DEV];
    int n = ndevs;
    for (int i = 0; i < n; i++) pf[i] = (struct pollfd){ .fd = devs[i].fd, .events = POLLIN };
    if (poll(pf, n, timeout) <= 0) return;
    for (int i = n - 1; i >= 0; i--) {
        if (!pf[i].revents) continue;
        Dev *d = &devs[i];
        struct input_event ev[64];
        ssize_t got;
        while ((got = read(d->fd, ev, sizeof ev)) > 0) {
            for (size_t k = 0; k < got / sizeof *ev; k++) {
                int c = ev[k].code, v = ev[k].value;
                unsigned before = d->hat | d->stick | (d->keys & (IN_LEFT | IN_RIGHT));
                if (!d->pad) continue;
                if (ev[k].type == EV_SYN && c == SYN_DROPPED) { read_keys(d); d->hat = d->stick = 0; }
                else if (ev[k].type == EV_KEY) {
                    if (v == 1) { d->keys |= map_key(d, c); press(d, c, ev[k].input_event_sec + ev[k].input_event_usec / 1e6); }
                    else if (v == 0) d->keys &= ~map_key(d, c);
                } else if (ev[k].type == EV_ABS) {
                    if (c == ABS_X) d->stick = axis(d->stick, &d->ax[0], v, IN_LEFT, IN_RIGHT);
                    else if (c == ABS_HAT0X) d->hat = v < 0 ? IN_LEFT : v > 0 ? IN_RIGHT : 0;
                }
                steer(d, before, d->hat | d->stick | (d->keys & (IN_LEFT | IN_RIGHT)));
            }
        }
        if (got < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        Player *p = player_of(d->num);               /* unplugged: the score stays, the place is freed later */
        if (p) { p->gone = true; if (state == LOBBY) p->used = false; }
        ready[d->num / 64] &= ~(1ull << d->num % 64);
        close(d->fd);
        devs[i] = devs[--ndevs];
        dirty = true;
    }
}

/* ---------- screen ---------- */
static Image *c;
static float S;
static int X0, Y0;                      /* shake */

static int px(float v) { return (int)lroundf(v * S); }
static void centred(int font, float size, float x, float y, const char *s, uint32_t rgb, float alpha) {
    int z = px(size);
    draw_text(c, font, z, px(x) - text_width(font, z, s) / 2 + X0, px(y) + Y0, s, rgb, alpha, 0);
}
static int hint(int x, int y, const char *button, const char *what) {
    int size = px(26), pad = px(15), h = px(44), w = text_width(BOLD, size, button) + 2 * pad;
    if (w < h) w = h;
    round_rect(c, x, y - h * .7f, w, h, h / 2.0f, WHITE, .18f);
    draw_text(c, BOLD, size, x + (w - text_width(BOLD, size, button)) / 2, y, button, WHITE, 1, 0);
    x += w + px(11);
    return x + draw_text(c, REGULAR, size, x, y, what, 0xc8ccd2, 1, 0) + px(38);
}
static void bar(void) { fill_rect(c, 0, c->h - px(130), c->w, px(130), DARK, 1); }
static const char *name_of(const Player *p, char *b, size_t n) {
    if (p->computer) snprintf(b, n, "Computer"); else snprintf(b, n, "Player %d", p->number);
    return b;
}
static const char *score_text(int team, char *b, size_t n) {
    if (members(RED) == members(BLUE)) snprintf(b, n, "%d", total(team));
    else snprintf(b, n, "%.1f", total(team) / (float)(members(team) ? members(team) : 1));
    return b;
}

static void background(float at) {
    int x = (int)(c->w * at);
    fill_rect(c, 0, 0, x, c->h, team_rgb[RED], 1);
    fill_rect(c, x, 0, c->w - x, c->h, team_rgb[BLUE], 1);
}

static void draw_lobby(float W) {
    char b[100];
    double t = now();
    background(0.5f);
    for (int team = 0; team < 2; team++) {
        float cx = W * (team ? .75f : .25f);
        centred(BOLD, 120, cx, 230, team_name[team], WHITE, 1);
        snprintf(b, sizeof b, wins[team] == 1 ? "%d win" : "%d wins", wins[team]);
        centred(REGULAR, 34, cx, 290, b, WHITE, .8f);
        int row = 0;
        for (int i = 0; i < MAX_PLAYERS; i++) {
            if (!pl[i].used || pl[i].team != team) continue;
            float flash = (float)fmax(0, 1 - (t - pl[i].hit) / .25), h = 62, y = 330 + row++ * 72;
            round_rect(c, px(cx - 230), px(y), px(460), px(h), 14 * S, WHITE, .16f + .84f * flash);
            int z = px(34);
            name_of(&pl[i], b, sizeof b);
            draw_text(c, BOLD, z, px(cx) - text_width(BOLD, z, b) / 2, px(y + 43), b, mix(WHITE, team_rgb[team], flash), 1, 0);
        }
        if (!row) centred(REGULAR, 34, cx, 375, humans() ? "The computer will play" : "Press A to join", WHITE, .85f);
    }
    int waiting = 0;
    for (int i = 0; i < ndevs; i++) waiting += devs[i].pad && !player_of(devs[i].num);
    if (input_pads() == 0) snprintf(b, sizeof b, "Connect a controller to play");
    else if (waiting && humans()) snprintf(b, sizeof b, waiting == 1 ? "1 more controller can join: press A" : "%d more controllers can join: press A", waiting);
    else snprintf(b, sizeof b, "Most presses of A in %d seconds wins", ROUND);
    int z = px(32), w = text_width(BOLD, z, b) + px(64);
    round_rect(c, px(W / 2) - w / 2, px(52), w, px(64), 32 * S, DARK, 1);
    draw_text(c, BOLD, z, px(W / 2) - w / 2 + px(32), px(95), b, WHITE, 1, 0);
    bar();
    int x = px(96), y = c->h - px(54);
    x = hint(x, y, "A", "Join");
    x = hint(x, y, "Left / Right", "Change team");
    x = hint(x, y, "B", "Leave");
    x = hint(x, y, "Start", "Play");
    hint(x, y, "Select", "Quit");
}

static void draw_scores(float W, double t) {
    char b[100], n[60];
    for (int team = 0; team < 2; team++) {
        float cx = W * (team ? .75f : .25f);
        bool bump = false;
        for (int i = 0; i <= MAX_PLAYERS; i++) bump |= pl[i].used && pl[i].team == team && t - pl[i].hit < .05;
        centred(BOLD, 64, cx, 230, team_name[team], WHITE, .9f);
        centred(BOLD, bump ? 330 : 300, cx, 590, score_text(team, b, sizeof b), WHITE, 1);
        int k = 0, count = members(team);
        for (int i = 0; i <= MAX_PLAYERS; i++) {
            if (!pl[i].used || pl[i].team != team) continue;
            float flash = (float)fmax(0, 1 - (t - pl[i].hit) / .12), w = 260;
            int col = k % 3, row = k / 3, in_row = count - row * 3 < 3 ? count - row * 3 : 3;
            float x = cx + (col - (in_row - 1) / 2.0f) * (w + 16), y = 730 + row * 72;
            round_rect(c, px(x - w / 2), px(y), px(w), px(58), 14 * S, WHITE, .16f + .84f * flash);
            snprintf(b, sizeof b, "%s  %d", name_of(&pl[i], n, sizeof n), pl[i].score);
            int z = px(28);
            draw_text(c, BOLD, z, px(x) - text_width(BOLD, z, b) / 2, px(y + 39), b, mix(WHITE, team_rgb[team], flash), 1, 0);
            k++;
        }
    }
    if (members(RED) != members(BLUE)) centred(REGULAR, 30, W / 2, 1030, "Uneven teams: the average per player counts", WHITE, .9f);
}

static void disc(float W, const char *s, float size, uint32_t rgb) {
    float r = size * .78f, cy = 190;
    round_rect(c, px(W / 2 - r), px(cy - r), px(2 * r), px(2 * r), r * S, DARK, 1);
    centred(BOLD, size, W / 2, cy + size * .36f, s, rgb, 1);
}

static void draw_result(float W, double t) {
    float e = (float)(t - t0), k = fminf(1, e / .35f);
    char b[200], n[60], r[20], u[20];
    k = 1 - (1 - k) * (1 - k);
    if (winner == DRAW) background(split + (.5f - split) * k);
    else background(split + ((winner == RED ? 1.0f : 0.0f) - split) * k);
    if (e < .6f) {                                   /* the boom shakes the screen */
        float a = 34 * (1 - e / .6f);
        X0 = px(a * sinf(e * 95)); Y0 = px(a * cosf(e * 71));
    }
    if (winner != DRAW)                              /* confetti */
        for (int i = 0; i < 90; i++) {
            float h1 = fmodf(i * 0.61803f, 1), h2 = fmodf(i * 0.41421f + .3f, 1), fall = e * (330 + 260 * h2) - 900 * h2 - 60;
            if (fall < -40 || fall > 1080) continue;
            float x = h1 * W + 40 * sinf(e * 3 + i), wd = 22 * fabsf(cosf(e * 5 + i)) + 4;
            fill_rect(c, px(x), px(fall), px(wd), px(15), i % 3 == 0 ? AMBER : i % 3 == 1 ? WHITE : mix(team_rgb[winner], WHITE, .55f), .9f);
        }
    if (winner == DRAW) snprintf(b, sizeof b, "IT'S A DRAW"); else snprintf(b, sizeof b, "%s WINS!", team_name[winner]);
    centred(BOLD, 210, W / 2, 400, b, WHITE, 1);
    int first = winner == BLUE ? BLUE : RED;
    snprintf(b, sizeof b, "%s to %s%s", score_text(first, r, sizeof r), score_text(!first, u, sizeof u),
             tie_break ? ", but they got there first" : members(RED) != members(BLUE) ? " per player" : "");
    centred(BOLD, 64, W / 2, 510, b, WHITE, 1);
    if (e > .5f) {
        int order[MAX_PLAYERS + 1], m = 0;
        for (int i = 0; i <= MAX_PLAYERS; i++) if (pl[i].used) order[m++] = i;
        for (int i = 0; i < m; i++) for (int j = i + 1; j < m; j++) if (pl[order[j]].score > pl[order[i]].score) { int z = order[i]; order[i] = order[j]; order[j] = z; }
        for (int i = 0; i < m; i++) {
            const Player *p = &pl[order[i]];
            float y = 560 + i * 40;
            round_rect(c, px(W / 2 - 330), px(y + 10), px(24), px(24), 12 * S, WHITE, 1);
            round_rect(c, px(W / 2 - 327), px(y + 13), px(18), px(18), 9 * S, team_rgb[p->team], 1);
            draw_text(c, BOLD, px(30), px(W / 2 - 290), px(y + 33), name_of(p, n, sizeof n), WHITE, 1, 0);
            snprintf(b, sizeof b, "%d presses", p->score);
            draw_text(c, REGULAR, px(30), px(W / 2 - 60), px(y + 33), b, WHITE, 1, 0);
            snprintf(b, sizeof b, "%.1f a second", p->score / (float)ROUND);
            draw_text(c, REGULAR, px(30), px(W / 2 + 150), px(y + 33), b, WHITE, 1, 0);
        }
    }
    X0 = Y0 = 0;
    if (e > 2) {
        bar();
        int x = hint(px(96), c->h - px(54), "Start", "Play again");
        hint(x, c->h - px(54), "B", "Teams");
    }
}

static void paint(void) {
    double t = now();
    c = display_canvas();
    S = fminf(c->h / 1080.0f, c->w / 1600.0f);
    float W = c->w / S;
    if (state == LOBBY) draw_lobby(W);
    else if (state == COUNT) {
        char b[16];
        background(split);
        draw_scores(W, t);
        snprintf(b, sizeof b, "%d", 3 - (beats > 0 ? beats - 1 : 0));
        disc(W, b, 200, AMBER);
    } else if (state == PLAY) {
        char b[16];
        background(split);
        draw_scores(W, t);
        int left = (int)ceil(end_at - t);
        snprintf(b, sizeof b, "%d", left < 0 ? 0 : left);
        if (t - go_at < .7) disc(W, "GO!", 150, AMBER); else disc(W, b, 160, left <= 3 ? AMBER : WHITE);
    } else draw_result(W, t);
    if (t < toast_until) {
        int z = px(32), w = text_width(BOLD, z, toast) + px(64);
        round_rect(c, px(W / 2) - w / 2, px(800), w, px(70), 35 * S, DARK, 1);
        draw_text(c, BOLD, z, px(W / 2) - w / 2 + px(32), px(846), toast, AMBER, 1, 0);
    }
    display_present();
}

/* ---------- time passing ---------- */
static void advance(float dt) {
    double t = now();
    if (state == COUNT) {
        split += (.5f - split) * fminf(1, dt * 8);
        int beat = (int)((t - t0) / .8) + 1;
        if (beat > beats) {
            beats = beat;
            if (beat <= 3) sound_play(S_BEEP, .7f);
            else {
                sound_play(S_GO, .8f);
                state = PLAY;
                go_at = t; end_at = t + ROUND;
                cpu_next = t + .25;
                beats = 0;
            }
        }
    } else if (state == PLAY) {
        Player *cpu = &pl[MAX_PLAYERS];
        while (cpu->used && t >= cpu_next && cpu_next < end_at) {       /* about six and a half a second */
            point(cpu, cpu_next);
            cpu_next += .11 + .09 * (rand() / (double)RAND_MAX);
        }
        int left = (int)ceil(end_at - t);
        if (left <= 3 && left > 0 && left != beats) { beats = left; sound_play(S_TICK, .7f); }
        float r = total(RED) / fmaxf(1, members(RED)), b = total(BLUE) / fmaxf(1, members(BLUE));
        float goal = .5f + fmaxf(-.36f, fminf(.36f, (r - b) / (r + b + 12) * 1.6f));
        split += (goal - split) * fminf(1, dt * 10);
        if (t >= end_at + .03) finish();             /* a moment for presses already on their way */
    } else if (state == RESULT && !beats && t - t0 > .45) {
        beats = 1;
        if (winner != DRAW) sound_play(S_WIN, .8f);
    }
}

int main(void) {
    draw_init();
    srand((unsigned)time(NULL));
    sound_start(sound_names, sizeof sound_names / sizeof *sound_names);
    double prev = now(), next_check = 0, next_open = 0, give_up = now() + 30;
    while (!quit) {
        double t = now();
        bool flashing = t < toast_until + .1;
        for (int i = 0; i < MAX_PLAYERS; i++) flashing |= pl[i].used && t - pl[i].hit < .35;
        bool moving = state != LOBBY || flashing;
        read_controllers(moving ? 0 : 100);
        t = now();
        advance((float)fmin(t - prev, .05));
        prev = t;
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
            if (!display_is_open()) { usleep(10000); continue; }
        }
        if (dirty || moving) { dirty = false; paint(); }
    }
    display_close();
    return 0;
}
