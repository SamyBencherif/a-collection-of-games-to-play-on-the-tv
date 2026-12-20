/* Draw: a paint program for a TV and a gamepad. */
#include "input.c"                      /* the launcher's gamepad detection; raw state is read from its devices */
#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#include "../../apps/draw/src/stb_image_write.h"

enum { W = 1920, H = 960, BAR = 120, UNDO = 16 };
enum { PAPER = 0xffffff, INK = 0xf4f1ea, DIM = 0xa9adb3, BASE = 0x14181d };
enum { P_A = 1, P_B = 2, P_X = 4, P_Y = 8, P_L = 16, P_R = 32, P_L2 = 64, P_R2 = 128,
       P_START = 256, P_SELECT = 512, P_UP = 1024, P_DOWN = 2048, P_LEFT = 4096, P_RIGHT = 8192 };
enum { DRAWING, MENU, GALLERY };

static const uint32_t palette[] = { 0x1b1b1f, 0x7a7f87, 0x7b4a2d, 0xd7263d, 0xf46b1f, 0xf9c22e,
                                    0x3f9b45, 0x1fa7a0, 0x2673d9, 0x5b3fb5, 0xe0559f, 0xf3c3a0 };
static const int sizes[] = { 4, 8, 14, 24, 40, 64, 100 };
enum { NCOL = sizeof palette / sizeof *palette, NSIZE = sizeof sizes / sizeof *sizes };

static uint32_t *art;                   /* the picture, W x H */
static uint32_t *hist[UNDO + 1];        /* earlier pictures; hist[hpos] matches art when idle */
static int hpos, hlen;
static uint8_t *mask;                   /* how strongly the current stroke covers each pixel */
static float cx = W / 2.0f, cy = H / 2.0f, vx, vy;
static int colour, size_i = 2, screen, menu_sel;
static unsigned stroke;                 /* button that is drawing now, or 0 */
static char dir[900];
static int file_no;                     /* number of the open drawing */
static bool changed;
static double change_time, toast_until;
static char toast[120];
static pid_t saver;
static int *files, nfiles, gal;         /* gallery */
static Image preview;
static volatile sig_atomic_t quit;

static void on_term(int s) { (void)s; quit = 1; }
static void say(const char *s) { snprintf(toast, sizeof toast, "%s", s); toast_until = now() + 2.5; }

/* ---------- gamepad ---------- */
static unsigned buttons(const Dev *d, bool sony, int c) {
    switch (c) {
    case BTN_SOUTH: return d->swap_ab ? P_B : P_A;
    case BTN_EAST: return d->swap_ab ? P_A : P_B;
    case 0x133: return sony ? P_Y : P_X;             /* Xbox-type drivers call X "north" */
    case 0x134: return sony ? P_X : P_Y;
    case BTN_TL: case BTN_TOP2: return P_L;
    case BTN_TR: case BTN_PINKIE: return P_R;
    case BTN_TL2: case BTN_BASE: return P_L2;
    case BTN_TR2: case BTN_BASE2: return P_R2;
    case BTN_SELECT: case BTN_BASE3: return P_SELECT;
    case BTN_START: case BTN_BASE4: return P_START;
    case BTN_TRIGGER: return P_A;
    case BTN_THUMB: return P_B;
    case BTN_THUMB2: return P_X;
    case BTN_TOP: return P_Y;
    case BTN_DPAD_UP: return P_UP;
    case BTN_DPAD_DOWN: return P_DOWN;
    case BTN_DPAD_LEFT: return P_LEFT;
    case BTN_DPAD_RIGHT: return P_RIGHT;
    }
    return 0;
}

static float axis_of(int fd, int code) {             /* -1..1 around the middle of its range */
    struct input_absinfo a;
    if (ioctl(fd, EVIOCGABS(code), &a) || a.maximum <= a.minimum) return 0;
    return 2.0f * (a.value - a.minimum) / (a.maximum - a.minimum) - 1;
}

static unsigned read_pads(float *x, float *y) {
    unsigned held = 0;
    *x = *y = 0;
    for (int i = 0; i < ndevs; i++) {
        Dev *d = &devs[i];
        if (!d->pad) continue;
        uint64_t key[BITS(KEY_CNT)] = {0}, abs[BITS(ABS_CNT)] = {0};
        struct input_id id = {0};
        ioctl(d->fd, EVIOCGID, &id);
        ioctl(d->fd, EVIOCGKEY(sizeof key), key);
        ioctl(d->fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
        for (int c = BTN_JOYSTICK; c <= BTN_DPAD_RIGHT; c++)
            if (HAS(key, c)) held |= buttons(d, id.vendor == 0x054c, c);
        if (HAS(abs, ABS_HAT0X)) {
            float h = axis_of(d->fd, ABS_HAT0X), v = axis_of(d->fd, ABS_HAT0Y);
            held |= (h < -.5f ? P_LEFT : h > .5f ? P_RIGHT : 0) | (v < -.5f ? P_UP : v > .5f ? P_DOWN : 0);
        }
        /* Z and RZ are triggers only on pads whose right stick is RX/RY */
        if (HAS(abs, ABS_RX) && HAS(abs, ABS_Z)) {
            if (axis_of(d->fd, ABS_Z) > 0) held |= P_L2;
            if (axis_of(d->fd, ABS_RZ) > 0) held |= P_R2;
        }
        if (HAS(abs, ABS_X) && HAS(abs, ABS_Y)) {
            float ax = axis_of(d->fd, ABS_X), ay = axis_of(d->fd, ABS_Y), m = sqrtf(ax * ax + ay * ay);
            if (m > 0.16f) {                         /* dead zone, then gentle near the centre */
                float k = (fminf(m, 1) - 0.16f) / 0.84f;
                k = (0.25f * k + 0.75f * k * k) / m;
                *x += ax * k; *y += ay * k;
            }
        }
    }
    return held;
}

/* ---------- picture ---------- */
static void touch(void) { changed = true; change_time = now(); }

static void remember(void) {                         /* call after each finished change */
    if (hpos == UNDO) {
        uint32_t *first = hist[0];
        memmove(hist, hist + 1, UNDO * sizeof *hist);
        hist[UNDO] = first;
    } else hpos++;
    hlen = hpos;
    if (!hist[hpos]) hist[hpos] = malloc(W * H * 4);
    memcpy(hist[hpos], art, W * H * 4);
    touch();
}
static void reset_history(void) { hpos = hlen = 0; memcpy(hist[0], art, W * H * 4); }
static void step(int d) {
    if (hpos + d < 0 || hpos + d > hlen) { say(d < 0 ? "Nothing more to undo" : "Nothing to redo"); return; }
    hpos += d;
    memcpy(art, hist[hpos], W * H * 4);
    touch();
}

/* Adds a round-ended line to the stroke. Blending against the picture from before the stroke
   keeps edges smooth however often the line crosses itself. */
static void line_to(float x0, float y0, float x1, float y1, float r, uint32_t rgb) {
    int ax = (int)fmaxf(0, fminf(x0, x1) - r - 1), bx = (int)fminf(W - 1, fmaxf(x0, x1) + r + 1);
    int ay = (int)fmaxf(0, fminf(y0, y1) - r - 1), by = (int)fminf(H - 1, fmaxf(y0, y1) + r + 1);
    float dx = x1 - x0, dy = y1 - y0, len = dx * dx + dy * dy;
    for (int y = ay; y <= by; y++)
        for (int x = ax; x <= bx; x++) {
            float px = x + .5f - x0, py = y + .5f - y0, t = len > 0 ? (px * dx + py * dy) / len : 0;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            float ex = px - t * dx, ey = py - t * dy, c = r + .5f - sqrtf(ex * ex + ey * ey);
            int m = c <= 0 ? 0 : c >= 1 ? 255 : (int)(c * 255), i = y * W + x;
            if (m > mask[i]) { mask[i] = m; art[i] = mix(hist[hpos][i], rgb, m / 255.0f); }
        }
}

static bool alike(uint32_t a, uint32_t b) {
    int r = (int)(a >> 16 & 255) - (int)(b >> 16 & 255), g = (int)(a >> 8 & 255) - (int)(b >> 8 & 255), l = (int)(a & 255) - (int)(b & 255);
    return r * r + g * g + l * l < 60 * 60;
}

static void fill(int x, int y, uint32_t rgb) {
    uint32_t from = art[y * W + x];
    if (from == rgb) return;
    int *stack = malloc(W * H * sizeof *stack), n = 0;
    memset(mask, 0, W * H);
    stack[n++] = y * W + x;
    mask[y * W + x] = 1;
    while (n) {                                      /* each pixel is queued at most once */
        int i = stack[--n], px = i % W, py = i / W;
        const int nb[4] = { px ? i - 1 : -1, px < W - 1 ? i + 1 : -1, py ? i - W : -1, py < H - 1 ? i + W : -1 };
        for (int k = 0; k < 4; k++) {
            int j = nb[k];
            if (j < 0 || mask[j]) continue;
            if (alike(art[j], from)) { mask[j] = 1; stack[n++] = j; }
            else mask[j] = 2;                        /* soft edge of a line: tint it so no pale rim is left */
        }
    }
    free(stack);
    for (int i = 0; i < W * H; i++) if (mask[i]) art[i] = mask[i] == 1 ? rgb : mix(art[i], rgb, .5f);
    remember();
}

/* ---------- files ---------- */
static void path_of(int no, char *p, size_t n) { snprintf(p, n, "%s/drawing-%03d.png", dir, no); }

static int by_number(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static void list_files(void) {
    DIR *d = opendir(dir);
    nfiles = 0;
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        int no, end = 0;
        if (sscanf(e->d_name, "drawing-%d.png%n", &no, &end) != 1 || !end || e->d_name[end] || no < 1) continue;
        files = realloc(files, (nfiles + 1) * sizeof *files);
        files[nfiles++] = no;
    }
    closedir(d);
    if (nfiles) qsort(files, nfiles, sizeof *files, by_number);
}

static bool write_png(void) {                        /* a half-written file never replaces a good one */
    char p[1000], tmp[1000];
    path_of(file_no, p, sizeof p);
    snprintf(tmp, sizeof tmp, "%s/saving.tmp", dir);
    unsigned char *rgb = malloc(W * H * 3);
    if (!rgb) return false;
    for (int i = 0; i < W * H; i++) { rgb[i * 3] = art[i] >> 16; rgb[i * 3 + 1] = art[i] >> 8; rgb[i * 3 + 2] = art[i]; }
    stbi_write_png_compression_level = 5;
    bool ok = stbi_write_png(tmp, W, H, 3, rgb, W * 3) != 0;
    free(rgb);
    if (ok) {
        int f = open(tmp, O_RDONLY | O_CLOEXEC);
        ok = f >= 0 && fsync(f) == 0;
        if (f >= 0) close(f);
    }
    if (ok) ok = rename(tmp, p) == 0;
    if (!ok) unlink(tmp);
    return ok;
}

static void collect_saver(bool wait) {
    int st;
    if (!saver || waitpid(saver, &st, wait ? 0 : WNOHANG) != saver) return;
    saver = 0;
    if (!WIFEXITED(st) || WEXITSTATUS(st)) { touch(); if (!quit) say("Could not save. Is the drive plugged in?"); }
}
static bool save_now(void) {
    collect_saver(true);
    if (!changed) return true;
    bool ok = write_png();
    if (ok) changed = false; else say("Could not save. Is the drive plugged in?");
    return ok;
}
static void save_in_background(void) {               /* the copy saves while drawing carries on */
    if (saver) return;
    saver = fork();
    if (!saver) { signal(SIGTERM, SIG_DFL); _exit(write_png() ? 0 : 1); }
    if (saver < 0) { saver = 0; change_time = now(); return; }
    changed = false;
}

static bool open_drawing(int no) {
    char p[1000];
    uint32_t avg;
    Image im;
    path_of(no, p, sizeof p);
    if (!load_cover(p, &im, W, H, &avg)) return false;
    memcpy(art, im.px, W * H * 4);
    free(im.px);
    file_no = no;
    reset_history();
    changed = false;
    return true;
}
static void new_drawing(void) {
    list_files();
    int last = nfiles ? files[nfiles - 1] : 0;
    file_no = last + 1;
    for (int i = 0; i < W * H; i++) art[i] = PAPER;
    reset_history();
    changed = false;
}
static void show_preview(void) {
    char p[1000];
    uint32_t avg;
    free(preview.px);
    memset(&preview, 0, sizeof preview);
    path_of(files[gal], p, sizeof p);
    load_cover(p, &preview, 1280, 640, &avg);
}

static void choose_folder(void) {
    const char *home = getenv("HOME");
    char here[700];
    if (getcwd(here, sizeof here)) {
        snprintf(dir, sizeof dir, "%s/drawings", here);
        mkdir(dir, 0755);
        if (!access(dir, W_OK)) return;
    }
    snprintf(dir, sizeof dir, "%s/drawings", home ? home : "/tmp");
    mkdir(dir, 0755);
}

/* ---------- screen ---------- */
static void ring(Image *c, float x, float y, float r, float width, uint32_t rgb) {
    for (int j = (int)(y - r - width - 1); j <= y + r + width + 1; j++)
        for (int i = (int)(x - r - width - 1); i <= x + r + width + 1; i++) {
            if (i < 0 || j < 0 || i >= c->w || j >= c->h) continue;
            float dx = i + .5f - x, dy = j + .5f - y, a = width / 2 + .5f - fabsf(sqrtf(dx * dx + dy * dy) - r);
            if (a > 0) { uint32_t *p = &c->px[(size_t)j * c->w + i]; *p = mix(*p, rgb, a > 1 ? 1 : a); }
        }
}
static void dot(Image *c, float x, float y, float r, uint32_t rgb) { round_rect(c, x - r, y - r, 2 * r, 2 * r, r, rgb, 1); }

static int hint(Image *c, float S, int x, int y, const char *button, const char *what) {
    int size = (int)(24 * S), pad = (int)(12 * S), h = (int)(38 * S), w = text_width(BOLD, size, button) + 2 * pad;
    if (w < h) w = h;
    round_rect(c, x, y - h * .72f, w, h, h / 2.0f, INK, .16f);
    draw_text(c, BOLD, size, x + (w - text_width(BOLD, size, button)) / 2, y, button, INK, 1, 0);
    x += w + (int)(9 * S);
    return x + draw_text(c, REGULAR, size, x, y, what, DIM, 1, 0) + (int)(24 * S);
}

static const char *items[] = { "Back to drawing", "Redo", "New drawing", "My drawings", "Quit" };
enum { NITEMS = 5 };

static void paint_screen(void) {
    Image *c = display_canvas();
    /* Fit 16:9 inside whatever the TV offers */
    float S = fminf(c->w / (float)W, c->h / (float)(H + BAR));
    int ox = (int)((c->w - W * S) / 2), oy = (int)((c->h - (H + BAR) * S) / 2), vw = (int)(W * S), vh = (int)(H * S);
    static int cols[8192];
    if (vw > 8192) return;
    if (ox || oy) fill_rect(c, 0, 0, c->w, c->h, BASE, 1);
    for (int x = 0; x < vw; x++) cols[x] = (int)(((int64_t)x * W) / vw);
    for (int y = 0; y < vh; y++) {
        uint32_t *d = c->px + (size_t)(y + oy) * c->w + ox, *s = art + (size_t)((int64_t)y * H / vh) * W;
        if (vw == W) memcpy(d, s, W * 4);
        else for (int x = 0; x < vw; x++) d[x] = s[cols[x]];
    }
    float bar = oy + vh, mid = bar + 52 * S;
    fill_rect(c, ox, (int)bar, vw, c->h - (int)bar, BASE, 1);

    if (screen == DRAWING) {
        float r = sizes[size_i] / 2.0f * S, x = ox + cx * S, y = oy + cy * S;
        if (r < 3 * S) r = 3 * S;
        if (stroke != P_A) { ring(c, x, y, r + 2 * S, 4 * S, 0x101216); ring(c, x, y, r + 2 * S, 2 * S, 0xffffff); }
        else ring(c, x, y, r + 2 * S, 1.5f * S, 0x8a8f96);
        if (!stroke) dot(c, x, y, 2.5f * S, palette[colour]);
    }

    int base = (int)(mid + 9 * S), x = ox + (int)(96 * S);
    x = hint(c, S, x, base, "LT", "") - (int)(4 * S);
    for (int i = 0; i < NCOL; i++, x += (int)(44 * S)) {
        if (i == colour) dot(c, x + 12 * S, mid, 23 * S, INK);
        dot(c, x + 12 * S, mid, (i == colour ? 18 : 15) * S, palette[i]);
        if (i != colour) ring(c, x + 12 * S, mid, 15 * S, 1.5f * S, 0x4a5058);
    }
    x = hint(c, S, x + (int)(4 * S), base, "RT", "") + (int)(6 * S);
    x = hint(c, S, x, base, "L", "") - (int)(16 * S);
    float shown = fminf(sizes[size_i] / 2.0f, 34) * S;
    dot(c, x + 36 * S, mid, shown < 2 ? 2 : shown, INK);
    x = hint(c, S, x + (int)(80 * S), base, "R", "");
    if (input_pads()) {
        x = hint(c, S, x, base, "A", "Draw");
        x = hint(c, S, x, base, "B", "Erase");
        x = hint(c, S, x, base, "X", "Undo");
        x = hint(c, S, x, base, "Y", "Fill");
        hint(c, S, x, base, "Start", "Menu");
    } else draw_text(c, REGULAR, (int)(28 * S), x, base, "Connect a gamepad to draw", 0xf2b84b, 1, 0);

    if (screen == MENU) {
        fill_rect(c, ox, oy, vw, vh, 0x0b0d10, .6f);
        int w = (int)(560 * S), row = (int)(88 * S), h = row * NITEMS + (int)(48 * S), mx = ox + (vw - w) / 2, my = oy + (vh - h) / 2;
        round_rect(c, mx, my, w, h, 22 * S, 0x23282f, 1);
        for (int i = 0; i < NITEMS; i++) {
            int ry = my + (int)(24 * S) + i * row;
            bool on = i == menu_sel;
            if (on) round_rect(c, mx + 24 * S, ry + 5 * S, w - 48 * S, row - 10 * S, 14 * S, INK, 1);
            draw_text(c, on ? BOLD : REGULAR, (int)(34 * S), mx + (int)(56 * S), ry + (int)(56 * S), items[i], on ? BASE : INK, 1, 0);
        }
    } else if (screen == GALLERY) {
        char s[80];
        fill_rect(c, ox, oy, vw, (int)(H * S) + (int)(BAR * S), BASE, 1);
        snprintf(s, sizeof s, "Drawing %d of %d", gal + 1, nfiles);
        draw_text(c, BOLD, (int)(38 * S), ox + (int)(320 * S), oy + (int)(112 * S), s, INK, 1, 0);
        if (preview.px) round_image(c, &preview, ox + 320 * S, oy + 150 * S, 1280 * S, 640 * S, 14 * S);
        else draw_text(c, REGULAR, (int)(34 * S), ox + (int)(320 * S), oy + (int)(480 * S), "This file could not be read", DIM, 1, 0);
        int hx = ox + (int)(320 * S), hy = oy + (int)(880 * S);
        hx = hint(c, S, hx, hy, "Left / Right", "Browse");
        hx = hint(c, S, hx, hy, "A", "Open");
        hint(c, S, hx, hy, "B", "Cancel");
    }
    if (now() < toast_until) {
        int size = (int)(30 * S), w = text_width(BOLD, size, toast) + (int)(56 * S), h = (int)(64 * S), tx = ox + (vw - w) / 2, ty = oy + (int)(60 * S);
        round_rect(c, tx, ty, w, h, h / 2.0f, 0x23282f, .95f);
        draw_text(c, BOLD, size, tx + (int)(28 * S), ty + (int)(42 * S), toast, INK, 1, 0);
    }
    display_present();
}

/* ---------- what buttons do ---------- */
static void end_stroke(void) { if (stroke) { stroke = 0; remember(); } }

static void menu_choose(void) {
    screen = DRAWING;
    if (menu_sel == 1) step(1);
    else if (menu_sel == 2) { if (save_now()) { new_drawing(); say("New drawing"); } }
    else if (menu_sel == 3) {
        if (!save_now()) return;
        list_files();
        if (!nfiles) { say("No drawings yet"); return; }
        gal = nfiles - 1;
        for (int i = 0; i < nfiles; i++) if (files[i] == file_no) gal = i;
        show_preview();
        screen = GALLERY;
    } else if (menu_sel == 4) quit = 1;
}

static void pressed_in_drawing(unsigned p, unsigned held) {
    if (p & P_START && !(held & P_SELECT)) { end_stroke(); screen = MENU; menu_sel = 0; return; }
    if (p & P_L && size_i > 0) size_i--;
    if (p & P_R && size_i < NSIZE - 1) size_i++;
    if (p & P_L2) colour = (colour + NCOL - 1) % NCOL;
    if (p & P_R2) colour = (colour + 1) % NCOL;
    if (stroke) return;
    if (p & P_X) step(-1);
    else if (p & P_Y) fill((int)cx, (int)cy, palette[colour]);
    else if (p & (P_A | P_B)) {
        stroke = p & P_A ? P_A : P_B;
        memset(mask, 0, W * H);
        line_to(cx, cy, cx, cy, sizes[size_i] / 2.0f, stroke == P_A ? palette[colour] : PAPER);
    }
}

int main(void) {
    struct sigaction sa = { .sa_handler = on_term };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    draw_init();
    art = malloc(W * H * 4); mask = calloc(W, H); hist[0] = malloc(W * H * 4);
    if (!art || !mask || !hist[0]) { fprintf(stderr, "not enough memory\n"); return 1; }
    choose_folder();
    new_drawing();                                   /* then carry on with the latest one, if any */
    if (nfiles) open_drawing(files[nfiles - 1]);

    double prev = now(), next_check = 0, next_open = 0, give_up = now() + 30;
    unsigned before = ~0u;                           /* ignore buttons still held from the launcher */
    bool dirty = true, active = false;
    int pads = -1;
    while (!quit) {
        float sx, sy;
        input_poll(active ? 0 : 100);
        unsigned held = read_pads(&sx, &sy), p = held & ~before;
        before = held;
        double t = now();
        float dt = (float)fmin(t - prev, 0.05);
        prev = t;

        if (screen == MENU) {
            if (p & P_UP || p & P_DOWN) menu_sel = (menu_sel + (p & P_DOWN ? 1 : NITEMS - 1)) % NITEMS;
            if (p & (P_B | P_START)) screen = DRAWING;
            else if (p & P_A) menu_choose();
        } else if (screen == GALLERY) {
            int g = gal + (p & P_RIGHT ? 1 : 0) - (p & P_LEFT ? 1 : 0);
            if (g >= 0 && g < nfiles && g != gal) { gal = g; show_preview(); }
            if (p & P_B) screen = DRAWING;
            else if (p & P_A) { if (open_drawing(files[gal])) screen = DRAWING; else say("This file could not be read"); }
        } else {
            pressed_in_drawing(p, held);
            float speed = 1150;
            /* The D-pad creeps, for fine work */
            float gx = sx * speed + ((held & P_RIGHT ? 1 : 0) - (held & P_LEFT ? 1 : 0)) * 90.0f;
            float gy = sy * speed + ((held & P_DOWN ? 1 : 0) - (held & P_UP ? 1 : 0)) * 90.0f;
            float k = 1 - expf(-dt * 28);            /* takes the jitter out of the stick */
            vx += (gx - vx) * k; vy += (gy - vy) * k;
            if (fabsf(vx) + fabsf(vy) < 2 && !gx && !gy) vx = vy = 0;
            float nx = fminf(W - 1, fmaxf(0, cx + vx * dt)), ny = fminf(H - 1, fmaxf(0, cy + vy * dt));
            if (nx != cx || ny != cy) {
                if (stroke) line_to(cx, cy, nx, ny, sizes[size_i] / 2.0f, stroke == P_A ? palette[colour] : PAPER);
                cx = nx; cy = ny;
                dirty = true;
            }
            if (stroke && !(held & stroke)) { end_stroke(); dirty = true; }
        }
        if (p) dirty = true;
        active = vx || vy || sx || sy || held & (P_UP | P_DOWN | P_LEFT | P_RIGHT);

        collect_saver(false);
        if (changed && !stroke && t - change_time > 2) save_in_background();
        if (toast_until && t > toast_until) { toast_until = 0; dirty = true; }
        else if (toast_until) dirty = true;
        if (input_pads() != pads) { pads = input_pads(); dirty = true; }

        if (t >= next_check) {
            next_check = t + 1;
            if (display_is_open() && !display_check()) display_close();
        }
        if (!display_is_open()) {
            if (t >= next_open) {
                next_open = t + 1;
                if (display_open()) { dirty = true; give_up = 1e18; }
                else if (t > give_up) { fprintf(stderr, "No screen is available to draw on.\n"); return 1; }
            }
            if (!display_is_open()) { active = false; continue; }
        }
        if (dirty) { paint_screen(); dirty = false; }
        else if (active) usleep(4000);
    }
    end_stroke();
    bool ok = save_now();
    display_close();
    if (!ok) fprintf(stderr, "The drawing could not be saved in %s\n", dir);
    return ok ? 0 : 1;
}
