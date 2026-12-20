#include "launcher.h"
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { INK = 0xf4f1ea, DIM = 0xa9adb3, BASE = 0x14181d, WARN = 0xf2b84b };
enum { HOME, MENU, MESSAGE };

static AppList apps;
static char drive[900] = "/media/launcher", root[1000];
static int sel, screen, menu_sel;
static float pos;                /* where the row is scrolled to; glides towards sel */
static float tr, tg, tb;         /* background colour, glides towards the selected app's */
static RunResult msg;
static bool no_pad, busy;

static const char *menu_items[] = { "Shut down", "Restart", "Back to apps" };

static int hint(Image *c, float S, int x, int y, const char *button, const char *what) {
    int size = (int)(26 * S), pad = (int)(16 * S), h = (int)(44 * S), w = text_width(BOLD, size, button) + 2 * pad;
    if (w < h) w = h;
    round_rect(c, x, y - h * 0.7f, w, h, h / 2.0f, INK, 0.16f);
    draw_text(c, BOLD, size, x + (w - text_width(BOLD, size, button)) / 2, y, button, INK, 1, 0);
    x += w + (int)(12 * S);
    x += draw_text(c, REGULAR, size, x, y, what, DIM, 1, 0);
    return x + (int)(44 * S);
}

static void notice(Image *c, float S, const char *title, const char *body) {
    draw_text(c, BOLD, (int)(64 * S), (int)(96 * S), (int)(480 * S), title, INK, 1, c->w - (int)(192 * S));
    draw_wrapped(c, REGULAR, (int)(34 * S), (int)(96 * S), (int)(550 * S), (int)(50 * S), (int)(1300 * S), 5, body, DIM, 1);
}

static void draw_card(Image *c, float S, int i) {
    const App *a = &apps.v[i];
    float k = i - pos, m = 96 * S, w = 480 * S, W = 704 * S, gap = 28 * S, bottom = 600 * S;
    float big = 1 - fabsf(k);
    if (big < 0) big = 0;
    float x = m + k * (w + gap) + (W - w) * (k < 0 ? 0 : k > 1 ? 1 : k);
    float cw = w + (W - w) * big, ch = cw * 9 / 16, y = bottom - ch, r = 14 * S;
    if (x > c->w || x + cw < 0) return;
    if (big > 0) { float o = 6 * S; round_rect(c, x - o, y - o, cw + 2 * o, ch + 2 * o, r + o, INK, big); }
    if (a->cover.px) round_image(c, &a->cover, x, y, cw, ch, r);
    else {
        char letter[8] = {0};
        int n = 1, size = (int)(ch * 0.5f);
        size -= size % 4;                            /* keeps the glyph cache small while gliding */
        while (n < 4 && ((unsigned char)a->name[n] & 0xc0) == 0x80) n++;
        memcpy(letter, a->name, n);
        round_rect(c, x, y, cw, ch, r, mix(a->tint, BASE, 0.25f), 1);
        draw_text(c, BOLD, size, (int)(x + cw / 2) - text_width(BOLD, size, letter) / 2, (int)(y + ch / 2 + size * 0.36f), letter, INK, 0.9f, 0);
    }
    if (a->problem[0]) round_rect(c, x, y, cw, ch, r, BASE, 0.55f);
    if (big < 0.5f) {
        float al = 1 - big * 2, lh = 60 * S;
        int top = (int)(y + ch - lh);                /* drawn through a clipped view: only the bottom corners are round */
        Image below = { c->w, c->h - top, c->px + (size_t)top * c->w };
        round_rect(&below, x, -2 * r, cw, y + ch - top + 2 * r, r, 0x0b0d10, 0.72f * al);
        draw_text(c, BOLD, (int)(28 * S), (int)(x + 20 * S), (int)(y + ch - 21 * S), a->name, INK, al, (int)(cw - 40 * S));
    }
}

static void draw_home(Image *c, float S) {
    int m = (int)(96 * S);
    draw_text(c, BOLD, (int)(38 * S), m, (int)(112 * S), "Apps", INK, 1, 0);
    if (apps.n) {
        char count[40];
        snprintf(count, sizeof count, "%d of %d", sel + 1, apps.n);
        int size = (int)(30 * S);
        draw_text(c, REGULAR, size, c->w - m - text_width(REGULAR, size, count), (int)(112 * S), count, DIM, 1, 0);
    }
    if (!apps.present) notice(c, S, "Plug in the apps drive", "Your apps will appear here as soon as the USB drive is connected.");
    else if (!apps.n) notice(c, S, "No apps yet", "Connect the drive to a computer and add a folder for each app inside \"apps\". The README on the drive shows how.");
    else {
        for (int i = 0; i < apps.n; i++) if (i != sel) draw_card(c, S, i);
        draw_card(c, S, sel);
        const App *a = &apps.v[sel];
        float al = 1 - fminf(1, fabsf(sel - pos) * 2);
        int y = (int)(704 * S), lh = (int)(46 * S), size = (int)(32 * S), w = (int)(1240 * S);
        draw_text(c, BOLD, (int)(62 * S), m, y, a->name, INK, al, c->w - 2 * m);
        y += (int)(66 * S);
        const char *warn = a->problem[0] ? a->problem : a->note;
        int used = draw_wrapped(c, REGULAR, size, m, y, lh, w, warn[0] ? 2 : 4, a->desc, mix(DIM, INK, 0.4f), al);
        if (warn[0]) draw_wrapped(c, REGULAR, size, m, y + used * lh, lh, w, 2, warn, WARN, al);
    }
    int x = m, y = (int)(1000 * S);
    if (no_pad) draw_text(c, REGULAR, (int)(28 * S), x, y, "Connect a gamepad to choose an app", WARN, 1, 0);
    else {
        if (apps.n && !apps.v[sel].problem[0]) x = hint(c, S, x, y, "A", "Open");
        x = hint(c, S, x, y, "Start", "Power");
        if (apps.n) hint(c, S, x, y, "Select + Start", "Hold to close an app");
    }
}

static void draw_menu(Image *c, float S) {
    fill_rect(c, 0, 0, c->w, c->h, 0x0b0d10, 0.72f);
    int w = (int)(620 * S), row = (int)(96 * S), h = row * 3 + (int)(48 * S), x = (c->w - w) / 2, y = (c->h - h) / 2;
    round_rect(c, x, y, w, h, 22 * S, 0x23282f, 1);
    for (int i = 0; i < 3; i++) {
        int ry = y + (int)(24 * S) + i * row;
        bool on = i == menu_sel;
        if (on) round_rect(c, x + 24 * S, ry + 6 * S, w - 48 * S, row - 12 * S, 14 * S, INK, 1);
        draw_text(c, on ? BOLD : REGULAR, (int)(36 * S), x + (int)(56 * S), ry + (int)(61 * S), menu_items[i], on ? BASE : INK, 1, 0);
    }
}

static void draw_message(Image *c, float S) {
    int m = (int)(96 * S);
    draw_text(c, BOLD, (int)(58 * S), m, (int)(230 * S), msg.title, INK, 1, c->w - 2 * m);
    draw_wrapped(c, REGULAR, (int)(28 * S), m, (int)(310 * S), (int)(42 * S), c->w - 2 * m, 15, msg.body, DIM, 1);
    hint(c, S, m, (int)(1000 * S), "A", "Back to apps");
}

/* Returns true while something is still moving. */
static bool draw(Image *c, float dt) {
    float S = c->h / 1080.0f;
    uint32_t t = apps.n ? mix(BASE, apps.v[sel].tint, 0.26f) : BASE;
    float k = dt < 0 ? 1 : 1 - expf(-dt * 14), kc = dt < 0 ? 1 : 1 - expf(-dt * 7);
    float gr = (t >> 16 & 255) - tr, gg = (t >> 8 & 255) - tg, gb = (t & 255) - tb;
    tr += gr * kc; tg += gg * kc; tb += gb * kc;
    pos += (sel - pos) * k;
    if (fabsf(sel - pos) < 0.002f) pos = sel;
    bool moving = pos != sel || fabsf(gr) + fabsf(gg) + fabsf(gb) > 1.5f;
    if (!moving) { tr = t >> 16 & 255; tg = t >> 8 & 255; tb = t & 255; }
    fill_rect(c, 0, 0, c->w, c->h, (uint32_t)(tr + .5f) << 16 | (uint32_t)(tg + .5f) << 8 | (uint32_t)(tb + .5f), 1);

    if (busy) {
        char s[300];
        snprintf(s, sizeof s, "Opening %s", apps.v[sel].name);
        int size = (int)(48 * S), w = text_width(BOLD, size, s);
        draw_text(c, BOLD, size, w < c->w * 0.9f ? (c->w - w) / 2 : c->w / 20, c->h / 2, s, INK, 1, (int)(c->w * 0.9f));
    } else if (screen == MESSAGE) draw_message(c, S);
    else {
        draw_home(c, S);
        if (screen == MENU) draw_menu(c, S);
    }
    return moving;
}

static void reload(void) {
    char keep[256] = "";
    if (apps.n) snprintf(keep, sizeof keep, "%s", apps.v[sel].id);
    apps_load(root, &apps);
    int old = sel;
    sel = 0;
    for (int i = 0; i < apps.n; i++) if (!strcmp(apps.v[i].id, keep)) sel = i;
    if (sel != old || pos > apps.n) pos = sel;
}

static void own_console(void) {
    ioctl(0, KDSETMODE, KD_GRAPHICS);                /* no console text behind or between apps */
}

static void open_selected(void) {
    App *a = &apps.v[sel];
    if (a->problem[0]) return;
    busy = true;
    draw(display_canvas(), -1);
    display_present();
    display_close();
    run_app(a, drive, &msg);
    busy = false;
    own_console();
    ioctl(0, VT_ACTIVATE, 1);
    screen = msg.failed ? MESSAGE : HOME;
    input_poll(0);
    input_pressed();
}

static int screenshot(const char *file, const char *size, const char *what) {
    Image c = { 1920, 1080, NULL };
    if (size) sscanf(size, "%dx%d", &c.w, &c.h);
    if (c.w < 320 || c.h < 240 || c.w > 8192 || c.h > 8192) return 2;
    c.px = calloc((size_t)c.w * c.h, 4);
    if (what && !strcmp(what, "menu")) screen = MENU;
    else if (what && *what) { sel = atoi(what); if (sel < 0 || sel >= apps.n) sel = 0; }
    draw(&c, -1);
    FILE *f = fopen(file, "wb");
    if (!f) { perror(file); return 1; }
    fprintf(f, "P6\n%d %d\n255\n", c.w, c.h);
    for (size_t i = 0; i < (size_t)c.w * c.h; i++) { fputc(c.px[i] >> 16, f); fputc(c.px[i] >> 8, f); fputc(c.px[i], f); }
    return fclose(f) ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc > 1 && argv[1][0] != '-') snprintf(drive, sizeof drive, "%s", argv[1]);
    else if (argc > 1) {
        printf("usage: pi-launcher [DRIVE]                       run on the TV (default %s)\n"
               "       pi-launcher DRIVE --list                  check every app in DRIVE/apps\n"
               "       pi-launcher DRIVE --screenshot FILE.ppm [WxH] [APP-NUMBER|menu]\n", drive);
        return 2;
    }
    snprintf(root, sizeof root, "%s/apps", drive);
    draw_init();
    if (argc > 2) {
        apps_load(root, &apps);
        if (!strcmp(argv[2], "--list")) {
            int bad = 0;
            for (int i = 0; i < apps.n; i++) {
                App *a = &apps.v[i];
                bad += a->problem[0] != 0;
                printf("%-7s %s  [%s]\n", a->problem[0] ? "PROBLEM" : a->note[0] ? "NOTE" : "OK", a->name, a->id);
                if (a->problem[0]) printf("        %s\n", a->problem);
                if (a->note[0]) printf("        %s\n", a->note);
            }
            if (!apps.n) printf("No apps found in %s\n", root);
            return bad != 0;
        }
        if (!strcmp(argv[2], "--screenshot") && argc > 3)
            return screenshot(argv[3], argc > 4 ? argv[4] : NULL, argc > 5 ? argv[5] : NULL);
        return 2;
    }

    run_init();
    own_console();
    ioctl(0, VT_ACTIVATE, 1);
    reload();
    double prev = now(), next_check = 0, next_open = 0, repeat = 0;
    bool dirty = true, moving = false;
    for (;;) {
        input_poll(moving ? 0 : repeat ? 30 : 250);
        double t = now();
        unsigned p = input_pressed(), dirs = input_held() & (IN_LEFT | IN_RIGHT | IN_UP | IN_DOWN);

        /* holding a direction repeats it */
        if (p & (IN_LEFT | IN_RIGHT | IN_UP | IN_DOWN)) repeat = t + 0.4;
        else if (!dirs) repeat = 0;
        else if (repeat && t >= repeat) { p |= dirs; repeat = t + 0.12; }

        if (p) dirty = true;
        if (display_is_open() && p) {
            if (screen == MESSAGE) {
                if (p & (IN_A | IN_B | IN_START)) screen = HOME;
            } else if (screen == MENU) {
                if (p & IN_UP && menu_sel > 0) menu_sel--;
                if (p & IN_DOWN && menu_sel < 2) menu_sel++;
                if (p & (IN_B | IN_START)) screen = HOME;
                else if (p & IN_A) {
                    if (menu_sel == 2) screen = HOME;
                    else {
                        power(menu_sel == 1);
                        screen = HOME;
                    }
                }
            } else {
                int s = sel;
                if (p & IN_LEFT) s--;
                if (p & IN_RIGHT) s++;
                if (p & IN_L) s -= 4;
                if (p & IN_R) s += 4;
                if (s > apps.n - 1) s = apps.n - 1;
                sel = s < 0 ? 0 : s;
                if (p & IN_START && !(input_held() & IN_SELECT)) { screen = MENU; menu_sel = 0; }
                else if (p & (IN_A | IN_B) && apps.n) {
                    open_selected();
                    prev = now();
                    next_check = next_open = 0;
                    moving = false;
                    dirty = true;
                }
            }
        }
        if (t >= next_check) {
            bool present, np = input_pads() == 0;
            next_check = t + 1;
            if (np != no_pad) { no_pad = np; dirty = true; }
            if (apps_signature(root, &present) != apps.sig || present != apps.present) { reload(); dirty = true; }
            if (display_is_open() && !display_check()) display_close();
        }
        if (!display_is_open() && t >= next_open) {
            next_open = t + 1;
            if (display_open()) dirty = true;
        }
        if (!display_is_open()) { moving = false; prev = now(); continue; }
        if (dirty || moving) {
            t = now();
            float dt = (float)(t - prev);
            moving = draw(display_canvas(), moving ? dt : 0.016f);
            prev = t;
            display_present();
            dirty = false;
        }
    }
}
