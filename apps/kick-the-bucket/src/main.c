/* Kick the Bucket, for a TV and a gamepad. A port of the p5.js game made for Never the Game Jam
   (https://samybencherif.itch.io/kick-the-bucket). Kick the bucket from crate to crate, scoop up each
   toy and drop it on its own plate, and keep away from the angry blocks.
   The rules follow the original sketch: it counts in ticks of 1/60 s and world units where a crate is 140. */
#include "input.c"                      /* the launcher's gamepad detection; raw state is read from its devices */
#include "sound.h"
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#include "third_party/stb_image.h"

#define PI 3.14159265358979323846f
enum { P_A = 1, P_B = 2, P_START = 4, P_SELECT = 8, P_UP = 16, P_DOWN = 32, P_LEFT = 64, P_RIGHT = 128, P_L = 256, P_R = 512 };
enum { WHITE = 0xffffff, DARK = 0x14181d, AMBER = 0xffd166 };
enum { SKY = 0x2ca3db, RED_BG = 0xaa001e, GREEN_BG = 0x00aa1e, OLIVE = 0x7c8123 };
enum { BLOCK = 140, REACH = 120, KICK_SPEED = 9, MAX_LEVELS = 30, MAX_OBJ = 400 };

static volatile sig_atomic_t quit;
static void on_term(int s) { (void)s; quit = 1; }

/* ---------- gamepad ---------- */
static unsigned buttons(const Dev *d, int c) {
    switch (c) {
    case BTN_SOUTH: return d->swap_ab ? P_B : P_A;
    case BTN_EAST: return d->swap_ab ? P_A : P_B;
    case BTN_TL: case BTN_TOP2: return P_L;
    case BTN_TR: case BTN_PINKIE: return P_R;
    case BTN_SELECT: case BTN_BASE3: return P_SELECT;
    case BTN_START: case BTN_BASE4: return P_START;
    case BTN_TRIGGER: return P_A;
    case BTN_THUMB: return P_B;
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

/* Buttons held on every pad (and a keyboard, handy for testing), and the left stick pushed furthest. */
static unsigned read_pads(float *x, float *y) {
    unsigned held = 0;
    float best = 0;
    *x = *y = 0;
    for (int i = 0; i < ndevs; i++) {
        Dev *d = &devs[i];
        if (!d->pad) {
            static const unsigned from[] = { IN_A, IN_B, IN_START, IN_SELECT, IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT, IN_L, IN_R };
            for (int k = 0; k < 10; k++) if (d->keys & from[k]) held |= 1u << k;
            continue;
        }
        uint64_t key[BITS(KEY_CNT)] = {0}, abs[BITS(ABS_CNT)] = {0};
        ioctl(d->fd, EVIOCGKEY(sizeof key), key);
        ioctl(d->fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
        for (int c = BTN_JOYSTICK; c <= BTN_DPAD_RIGHT; c++)
            if (HAS(key, c)) held |= buttons(d, c);
        if (HAS(abs, ABS_HAT0X)) {
            float h = axis_of(d->fd, ABS_HAT0X), v = axis_of(d->fd, ABS_HAT0Y);
            held |= (h < -.5f ? P_LEFT : h > .5f ? P_RIGHT : 0) | (v < -.5f ? P_UP : v > .5f ? P_DOWN : 0);
        }
        if (HAS(abs, ABS_X) && HAS(abs, ABS_Y)) {
            float ax = axis_of(d->fd, ABS_X), ay = axis_of(d->fd, ABS_Y), m = ax * ax + ay * ay;
            if (m > best) { best = m; *x = ax; *y = ay; }
        }
    }
    return held;
}

/* ---------- pictures ---------- */
typedef struct { int w, h; uint32_t *px; } Sprite;      /* premultiplied 0xAARRGGBB */
enum { SP_BUCKET, SP_BUCKET_DUCKY, SP_BUCKET_LADYBUG, SP_BUCKET_GUITAR, SP_DUCKY, SP_LADYBUG, SP_GUITAR,
       SP_CRATE, SP_GUM, SP_MEAN, SP_PLATE_DUCKY, SP_PLATE_LADYBUG, SP_PLATE_GUITAR,
       SP_BACKGROUND, SP_CREDITS, SP_TITLE, SP_PLAY, SP_LEVELS, SP_BACK, SP_CREDITS_BUTTON, NSPRITES };
static const char *sprite_files[NSPRITES] = {
    "Bucket", "ChickenBucket", "LadyBucket", "GuitarBucket", "Ducky", "Ladybug1", "Guitar",
    "Crate", "Bounce", "Meanblock", "Saveplate-ducky", "Saveplate-ladybug", "Saveplate-guitar",
    "Background", "Credits", "Title", "Button-Play", "Button-Levels", "Button-Back", "Button-Credits" };
static Sprite spr[NSPRITES];

static bool load_sprite(const char *name, Sprite *s) {
    char p[256];
    int ch;
    snprintf(p, sizeof p, "sprites/%s.png", name);
    unsigned char *d = stbi_load(p, &s->w, &s->h, &ch, 4);
    if (!d) { fprintf(stderr, "could not load %s\n", p); return false; }
    s->px = malloc((size_t)s->w * s->h * 4);
    for (size_t i = 0; i < (size_t)s->w * s->h; i++) {
        const unsigned char *q = d + i * 4;
        unsigned a = q[3];
        s->px[i] = a << 24 | (q[0] * a + 127) / 255 << 16 | (q[1] * a + 127) / 255 << 8 | (q[2] * a + 127) / 255;
    }
    stbi_image_free(d);
    return true;
}

static inline uint32_t lerp(uint32_t a, uint32_t b, unsigned f) {   /* all four channels, f out of 256 */
    uint32_t rb = ((a & 0xff00ff) * (256 - f) + (b & 0xff00ff) * f) >> 8 & 0xff00ff;
    uint32_t ag = ((a >> 8 & 0xff00ff) * (256 - f) + (b >> 8 & 0xff00ff) * f) >> 8 & 0xff00ff;
    return rb | ag << 8;
}
static inline uint32_t fade(uint32_t a, unsigned k) {
    return ((a & 0xff00ff) * k >> 8 & 0xff00ff) | ((a >> 8 & 0xff00ff) * k >> 8 & 0xff00ff) << 8;
}
static inline void over(uint32_t *d, uint32_t s) {
    unsigned a = s >> 24, ia = 255 - a;
    if (a == 255) { *d = s & 0xffffff; return; }
    if (!a) return;
    *d = (((*d & 0xff00ff) * ia >> 8 & 0xff00ff) + (s & 0xff00ff)) | (((*d & 0xff00) * ia >> 8 & 0xff00) + (s & 0xff00));
}
static inline uint32_t texel(const Sprite *s, int x, int y) {
    return x < 0 || y < 0 || x >= s->w || y >= s->h ? 0 : s->px[(size_t)y * s->w + x];
}

/* Draws a sprite centred on (cx,cy), sx/sy screen pixels per sprite pixel, turned clockwise by rot. */
static void blit(Image *c, const Sprite *s, float cx, float cy, float sx, float sy, float rot, float alpha, bool smooth) {
    float cs = cosf(rot), sn = sinf(rot), hw = s->w * sx / 2, hh = s->h * sy / 2;
    float ex = fabsf(cs) * hw + fabsf(sn) * hh + 2, ey = fabsf(sn) * hw + fabsf(cs) * hh + 2;
    int x0 = (int)fmaxf(0, floorf(cx - ex)), x1 = (int)fminf(c->w, ceilf(cx + ex));
    int y0 = (int)fmaxf(0, floorf(cy - ey)), y1 = (int)fminf(c->h, ceilf(cy + ey));
    unsigned k = alpha >= 1 ? 256 : (unsigned)(fmaxf(alpha, 0) * 256);
    if (!k || sx <= 0 || sy <= 0) return;
    float du = cs / sx, dv = -sn / sy;
    for (int y = y0; y < y1; y++) {
        float dx = x0 + .5f - cx, dy = y + .5f - cy;
        float u = (cs * dx + sn * dy) / sx + s->w / 2.0f, v = (-sn * dx + cs * dy) / sy + s->h / 2.0f;
        uint32_t *row = c->px + (size_t)y * c->w;
        for (int x = x0; x < x1; x++, u += du, v += dv) {
            uint32_t p;
            if (smooth) {
                float fu = u - .5f, fv = v - .5f;
                if (fu <= -1 || fv <= -1 || fu >= s->w || fv >= s->h) continue;
                int ix = (int)floorf(fu), iy = (int)floorf(fv);
                unsigned fx = (unsigned)((fu - ix) * 256), fy = (unsigned)((fv - iy) * 256);
                p = lerp(lerp(texel(s, ix, iy), texel(s, ix + 1, iy), fx),
                         lerp(texel(s, ix, iy + 1), texel(s, ix + 1, iy + 1), fx), fy);
            } else {
                if (u < 0 || v < 0 || u >= s->w || v >= s->h) continue;
                p = s->px[(size_t)(int)v * s->w + (int)u];
            }
            if (k < 256) p = fade(p, k);
            over(&row[x], p);
        }
    }
}

static void capsule(Image *c, float x0, float y0, float x1, float y1, float r, uint32_t rgb, float alpha) {
    int ax = (int)fmaxf(0, fminf(x0, x1) - r - 1), bx = (int)fminf(c->w - 1, fmaxf(x0, x1) + r + 1);
    int ay = (int)fmaxf(0, fminf(y0, y1) - r - 1), by = (int)fminf(c->h - 1, fmaxf(y0, y1) + r + 1);
    float dx = x1 - x0, dy = y1 - y0, len = dx * dx + dy * dy;
    for (int y = ay; y <= by; y++)
        for (int x = ax; x <= bx; x++) {
            float px = x + .5f - x0, py = y + .5f - y0, t = len > 0 ? (px * dx + py * dy) / len : 0;
            t = t < 0 ? 0 : t > 1 ? 1 : t;
            float d = hypotf(px - t * dx, py - t * dy), a = fminf(1, r - d + .5f);
            if (a > 0) { uint32_t *p = &c->px[(size_t)y * c->w + x]; *p = mix(*p, rgb, a * alpha); }
        }
}

static void triangle(Image *c, const float *v, uint32_t rgb, float alpha) {
    float minx = fminf(v[0], fminf(v[2], v[4])), maxx = fmaxf(v[0], fmaxf(v[2], v[4]));
    float miny = fminf(v[1], fminf(v[3], v[5])), maxy = fmaxf(v[1], fmaxf(v[3], v[5]));
    float area = (v[2] - v[0]) * (v[5] - v[1]) - (v[3] - v[1]) * (v[4] - v[0]), sg = area < 0 ? -1 : 1;
    for (int y = (int)fmaxf(0, miny - 1); y <= (int)fminf(c->h - 1, maxy + 1); y++)
        for (int x = (int)fmaxf(0, minx - 1); x <= (int)fminf(c->w - 1, maxx + 1); x++) {
            float d = 1e9f;
            for (int e = 0; e < 3; e++) {
                const float *a = v + 2 * e, *b = v + 2 * ((e + 1) % 3);
                float ex = b[0] - a[0], ey = b[1] - a[1], l = hypotf(ex, ey);
                float s = sg * (ex * (y + .5f - a[1]) - ey * (x + .5f - a[0])) / l;
                d = fminf(d, s);
            }
            float a = fminf(1, d + .5f);
            if (a > 0) { uint32_t *p = &c->px[(size_t)y * c->w + x]; *p = mix(*p, rgb, a * alpha); }
        }
}

static void outline(Image *c, int x, int y, int w, int h, int t, uint32_t rgb, float alpha) {
    fill_rect(c, x, y, w, t, rgb, alpha);
    fill_rect(c, x, y + h - t, w, t, rgb, alpha);
    fill_rect(c, x, y + t, t, h - 2 * t, rgb, alpha);
    fill_rect(c, x + w - t, y + t, t, h - 2 * t, rgb, alpha);
}

/* ---------- sounds ---------- */
enum { S_BOUNCE, S_CAPTURE, S_RELEASE = S_CAPTURE + 3, S_DEATH };
static const char *const sound_names[] = { "bounce", "capture1", "capture2", "capture3", "release", "death" };

/* ---------- levels and progress ---------- */
static char *level_text[MAX_LEVELS];
static int nlevels, level, unlocked;
static const char *messages[] = {
    "Welcome to our game :P", "Don't crash into meanies.", "Yes, you have to save all of them.",
    "Press B to restart at any time.", "This one's kind of hard!", "It's not sticky.", "", "Thanks for playing!" };

static void load_levels(void) {
    for (nlevels = 0; nlevels < MAX_LEVELS; nlevels++) {
        char p[64];
        snprintf(p, sizeof p, "levels/level_%d.txt", nlevels + 1);
        FILE *f = fopen(p, "rb");
        if (!f) break;
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        char *s = n > 0 ? malloc(n + 1) : NULL;
        if (s) s[fread(s, 1, n, f)] = 0;
        fclose(f);
        if (!s) break;                               /* an empty file ends the list */
        level_text[nlevels] = s;
    }
}

static void load_progress(void) {
    FILE *f = fopen("progress.txt", "r");
    if (!f) return;
    char line[100];
    int v;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "level %d", &v) == 1) level = v - 1;
        if (sscanf(line, "unlocked %d", &v) == 1) unlocked = v - 1;
    }
    fclose(f);
    if (unlocked >= nlevels) unlocked = nlevels - 1;
    if (unlocked < 0) unlocked = 0;
    if (level < 0 || level > unlocked) level = unlocked;
}

static void save_progress(void) {
    FILE *f = fopen("progress.tmp", "w");
    if (!f) return;
    fprintf(f, "level %d\nunlocked %d\n", level + 1, unlocked + 1);
    if (fclose(f) == 0) rename("progress.tmp", "progress.txt");
}

/* ---------- the game ---------- */
enum { CRATE, MEAN, GUM, PLATE, ITEM, BUCKET };
enum { DUCKY, LADYBUG, GUITAR };
typedef struct { int type, kind; float x, y, vx, vy, rot, ang; bool alive, inside; } Obj;
static Obj obj[MAX_OBJ];
static int nobj, bk;                                  /* bk: the bucket; kind is what it carries, -1 for nothing */
static float lo_x, lo_y, hi_x, hi_y;                  /* what the camera shows */
static long tick, time_start = -1, time_end = -1;
static int kicks;
static bool ever_kicked, layer_dirty = true;
static uint32_t bg = SKY;
static float aim = -PI / 2;
enum { NONE, WIN, NEXT, RESTART };
static int pending;
static long pending_at;

enum { MAIN, LEVELS, CREDITS, PLAYING };
static int screen = MAIN, sel, level_sel;             /* level_sel -1 is the Back button */
static bool dirty = true;
static char toast[120];
static double toast_until;
static void say(const char *s) { snprintf(toast, sizeof toast, "%s", s); toast_until = now() + 2.5; dirty = true; }

static int sprite_of(const Obj *o) {
    switch (o->type) {
    case CRATE: return SP_CRATE;
    case MEAN: return SP_MEAN;
    case GUM: return SP_GUM;
    case PLATE: return SP_PLATE_DUCKY + o->kind;
    case ITEM: return SP_DUCKY + o->kind;
    default: return o->kind < 0 ? SP_BUCKET : SP_BUCKET_DUCKY + o->kind;
    }
}

static int kind_of(const char *s) { return !strcmp(s, "ladybug") ? LADYBUG : !strcmp(s, "guitar") ? GUITAR : DUCKY; }

static void add(int type, int kind, float x, float y) {
    if (nobj == MAX_OBJ) return;
    obj[nobj] = (Obj){ .type = type, .kind = kind, .x = x, .y = y, .alive = true };
    const Sprite *s = &spr[sprite_of(&obj[nobj])];   /* sprites are shown at half size */
    lo_x = fminf(lo_x, x - s->w / 4.0f); hi_x = fmaxf(hi_x, x + s->w / 4.0f);
    lo_y = fminf(lo_y, y - s->h / 4.0f); hi_y = fmaxf(hi_y, y + s->h / 4.0f);
    nobj++;
}

static void load_level(int index) {
    nobj = 0;
    lo_x = lo_y = hi_x = hi_y = 0;
    if (index > unlocked) unlocked = index;
    save_progress();
    for (const char *s = level_text[index]; s && *s;) {
        const char *end = strchr(s, '\n');
        if (!end) end = s + strlen(s);
        char line[200], name[40], extra[40] = "";
        float x, y;
        size_t n = (size_t)(end - s) < sizeof line - 1 ? (size_t)(end - s) : sizeof line - 1;
        memcpy(line, s, n); line[n] = 0;
        s = *end ? end + 1 : end;
        if (!line[0] || line[0] == '/' || line[0] == ' ' || line[0] == '\t') continue;
        if (sscanf(line, "%39s %f %f %39s", name, &x, &y, extra) < 3) continue;
        x *= BLOCK; y *= -BLOCK;
        if (!strcmp(name, "crate")) add(CRATE, 0, x, y);
        else if (!strcmp(name, "meanblock")) add(MEAN, 0, x, y);
        else if (!strcmp(name, "gum")) add(GUM, 0, x, y);
        else if (!strcmp(name, "saveplate")) add(PLATE, kind_of(extra), x, y);
        else if (!strcmp(name, "ducky") || !strcmp(name, "ladybug") || !strcmp(name, "guitar")) add(ITEM, kind_of(name), x, y);
        else fprintf(stderr, "level %d: unknown thing \"%s\"\n", index + 1, name);
    }
    bk = nobj < MAX_OBJ ? nobj : MAX_OBJ - 1;
    obj[bk] = (Obj){ .type = BUCKET, .kind = -1, .x = 0, .y = 20, .alive = true };
    nobj = bk + 1;
    aim = -PI / 2;
    layer_dirty = true;
}

static void restart(void) {
    load_level(level);
    time_start = time_end = -1;
    kicks = 0;
    bg = SKY;
    pending = NONE;
}

static void schedule(int what, int ticks) { pending = what; pending_at = tick + ticks; }

static void clear_all_but_bucket(void) {
    for (int i = 0; i < nobj; i++) if (i != bk) obj[i].alive = false;
    layer_dirty = true;
}

static bool can_kick(void) {
    return screen == PLAYING && !pending && !obj[bk].vx && !obj[bk].vy;
}

static void kick(void) {
    Obj *b = &obj[bk];
    if (!can_kick()) return;
    kicks++;
    ever_kicked = true;
    if (time_start < 0) time_start = tick;
    b->vx = cosf(aim) * KICK_SPEED;
    b->vy = sinf(aim) * KICK_SPEED;
    b->ang = .12f * sinf(aim - (b->rot - PI / 2));   /* a kick off to one side sets it spinning */
}

static void to_menu(void) {
    screen = MAIN;
    sel = 0;
    nobj = 0;
    pending = NONE;
    bg = SKY;
    dirty = true;
}

static void fire(void) {
    int what = pending;
    pending = NONE;
    if (what == WIN) {
        bg = GREEN_BG;
        clear_all_but_bucket();
        schedule(NEXT, 60);
    } else if (what == NEXT) {
        if (level + 1 < nlevels) { level++; restart(); }
        else { to_menu(); say("You finished every level!"); }
    } else if (what == RESTART) restart();
}

/* One tick of 1/60 s. Each thing moves, then does what it does, in the level's order. */
static void step(void) {
    Obj *b = &obj[bk];
    for (int i = 0; i < nobj; i++) {
        Obj *o = &obj[i];
        if (!o->alive) continue;
        o->x += o->vx; o->y += o->vy; o->rot += o->ang;
        bool near = hypotf(b->x - o->x, b->y - o->y) < REACH, moving = b->vx || b->vy;
        switch (o->type) {
        case ITEM: {                                  /* toys wobble */
            static const float swing[] = { PI / 2, -2 * PI, -.1f }, freq[] = { 9, .3f, 16 };
            o->rot = swing[o->kind] * (float)(sin(tick * (double)PI * freq[o->kind] / 334) + 1) / 2;
            break;
        }
        case PLATE:
            if (moving && near && b->kind == o->kind) {
                sound_play(S_RELEASE, .9f);
                b->kind = -1;
                int left = 0;
                for (int k = 0; k < nobj; k++) left += obj[k].alive && obj[k].type == ITEM;
                if (!left) {
                    time_end = tick;
                    b->vx = b->vy = b->ang = 0;      /* so it cannot die after winning */
                    schedule(WIN, 42);
                }
            }
            break;
        case MEAN:
            if (near) {
                sound_play(S_DEATH, .9f);
                bg = RED_BG;
                b->vx = b->vy = b->ang = 0;
                clear_all_but_bucket();
                schedule(RESTART, 42);
            }
            break;
        case GUM:
            if (moving && near) {
                float m = hypotf(b->vx, b->vy), dx = b->x - o->x, dy = b->y - o->y, l = hypotf(dx, dy);
                if (!o->inside) { sound_play(S_BOUNCE, .9f); b->ang = -b->ang; }
                if (l > 0) { b->vx = dx / l * m; b->vy = dy / l * m; }
            }
            o->inside = moving && near;
            break;
        case BUCKET:
            if (o->kind < 0)
                for (int k = 0; k < nobj && o->kind < 0; k++) {
                    Obj *g = &obj[k];
                    if (g->alive && g->type == ITEM && hypotf(g->x - o->x, g->y - o->y) < REACH) {
                        o->kind = g->kind;
                        g->alive = false;
                        sound_play(S_CAPTURE + g->kind, .9f);
                    }
                }
            if (o->vx || o->vy)
                for (int k = 0; k < nobj; k++) {
                    Obj *g = &obj[k];
                    if (!g->alive || g->type != CRATE || hypotf(g->x - o->x, g->y - o->y) >= REACH) continue;
                    o->vx = o->vy = o->ang = 0;      /* land on the crate, standing up from it */
                    o->rot = roundf((atan2f(o->y - g->y, o->x - g->x) + PI / 2) / (PI / 2)) * (PI / 2);
                    o->x = g->x + REACH * cosf(o->rot - PI / 2);
                    o->y = g->y + REACH * sinf(o->rot - PI / 2);
                    aim = o->rot - PI / 2;
                    sound_play(S_BOUNCE, .9f);
                    break;
                }
            break;
        }
    }
    /* Flown off the screen: start the level again */
    if (!pending && (b->x < lo_x - 2 * BLOCK || b->x > hi_x + 2 * BLOCK || b->y < lo_y - 2 * BLOCK || b->y > hi_y + 2 * BLOCK))
        schedule(RESTART, 20);
    tick++;
    if (pending && tick >= pending_at) fire();
}

/* ---------- screen ---------- */
static Image *c;
static float S;                                       /* 1 on a 1080p TV */
static Image layer;                                   /* the sky and everything that stays still */
static int px(float v) { return (int)lroundf(v * S); }

static int chip(int x, int y, const char *button, const char *what) {
    int size = px(24), pad = px(13), h = px(40), w = text_width(BOLD, size, button) + 2 * pad;
    if (w < h) w = h;
    round_rect(c, x, y - h * .7f, w, h, h / 2.0f, WHITE, .25f);
    draw_text(c, BOLD, size, x + (w - text_width(BOLD, size, button)) / 2, y, button, WHITE, 1, 0);
    x += w + px(10);
    return x + draw_text(c, REGULAR, size, x, y, what, WHITE, 1, 0) + px(30);
}
static int chips_width(const char *const *k, int n) {
    int w = 0, size = px(24);
    for (int i = 0; i < n; i++) {
        int b = text_width(BOLD, size, k[2 * i]) + 2 * px(13);
        w += (b < px(40) ? px(40) : b) + px(10) + text_width(REGULAR, size, k[2 * i + 1]) + px(30);
    }
    return w - px(30);
}
/* A row of button hints on a dark band; right-aligned when right is set */
static void hints(const char *const *k, int n, bool right) {
    int w = chips_width(k, n), x = right ? c->w - w - px(40) : px(40), y = c->h - px(36);
    round_rect(c, x - px(18), y - px(42), w + px(36), px(60), px(30), DARK, .6f);
    for (int i = 0; i < n; i++) x = chip(x, y, k[2 * i], k[2 * i + 1]);
}

static void world_to_screen(float x, float y, float zoom, float *sx, float *sy) {
    *sx = zoom * (x - (lo_x + hi_x) / 2) + c->w / 2.0f;
    *sy = zoom * (y - (lo_y + hi_y) / 2) + c->h / 2.0f;
}
static float zoom_of(void) {
    return fminf(c->w / fmaxf(1, hi_x - lo_x), c->h / fmaxf(1, hi_y - lo_y)) * .9f;
}
static void draw_obj(Image *to, const Obj *o, float zoom) {
    float sx, sy;
    world_to_screen(o->x, o->y, zoom, &sx, &sy);
    blit(to, &spr[sprite_of(o)], sx, sy, zoom / 2, zoom / 2, o->rot, 1, true);
}

static void build_layer(float zoom) {
    if (layer.w != c->w || layer.h != c->h) {
        free(layer.px);
        layer.w = c->w; layer.h = c->h;
        layer.px = malloc((size_t)c->w * c->h * 4);
    }
    fill_rect(&layer, 0, 0, layer.w, layer.h, bg, 1);
    int alive = 0;
    for (int i = 0; i < nobj; i++) alive += obj[i].alive;
    if (alive > 1) {                                  /* the clouds drift a little with the camera */
        const Sprite *s = &spr[SP_BACKGROUND];
        blit(&layer, s, c->w / 2.0f - (lo_x + hi_x) / 2 * .2f * S, c->h / 2.0f - (lo_y + hi_y) / 2 * .2f * S, S, S, 0, 1, true);
    }
    for (int i = 0; i < nobj; i++)
        if (obj[i].alive && obj[i].type != ITEM && obj[i].type != BUCKET) draw_obj(&layer, &obj[i], zoom);
    layer_dirty = false;
}

static void paint_game(void) {
    float zoom = zoom_of(), bx, by;
    char b[64];
    if (layer_dirty || layer.w != c->w || layer.h != c->h) build_layer(zoom);
    memcpy(c->px, layer.px, (size_t)c->w * c->h * 4);
    for (int i = 0; i < nobj; i++)
        if (obj[i].alive && obj[i].type == ITEM) draw_obj(c, &obj[i], zoom);
    draw_obj(c, &obj[bk], zoom);

    if (can_kick()) {                                 /* where the kick will send it */
        world_to_screen(obj[bk].x, obj[bk].y, zoom, &bx, &by);
        float dx = cosf(aim), dy = sinf(aim), r0 = 72 * zoom, r1 = 190 * zoom, head = 30 * zoom, w = fmaxf(3, 5 * zoom);
        capsule(c, bx + dx * r0, by + dy * r0, bx + dx * r1, by + dy * r1, w, 0x00ff00, .55f);
        float tip[6] = { bx + dx * (r1 + head), by + dy * (r1 + head),
                         bx + dx * r1 - dy * head * .75f, by + dy * r1 + dx * head * .75f,
                         bx + dx * r1 + dy * head * .75f, by + dy * r1 - dx * head * .75f };
        triangle(c, tip, 0x00ff00, .55f);
    }

    int z = px(40);
    snprintf(b, sizeof b, "Kicks: %d", kicks);
    draw_text(c, REGULAR, z, px(10), px(52), b, WHITE, 1, 0);
    long t = time_start < 0 ? 0 : (time_end < 0 ? tick : time_end) - time_start;
    snprintf(b, sizeof b, "Time: %.2f", t / 60.0);
    draw_text(c, REGULAR, z, c->w - px(10) - text_width(REGULAR, z, b), px(52), b, WHITE, 1, 0);
    snprintf(b, sizeof b, "Level %d", level + 1);
    draw_text(c, BOLD, px(34), (c->w - text_width(BOLD, px(34), b)) / 2, px(50), b, WHITE, .9f, 0);
    if (level < (int)(sizeof messages / sizeof *messages))
        draw_text(c, REGULAR, px(30), px(16), c->h - px(26), messages[level], WHITE, 1, 0);
    static const char *const k[] = { "Stick", "Aim", "A", "Kick", "B", "Restart", "Start", "Menu" };
    if (!ever_kicked) hints(k, 4, true); else hints(k + 2, 3, true);
}

/* Menu layout, shared by drawing and choosing */
static float title_h(void) { return spr[SP_TITLE].h * (float)c->w / spr[SP_TITLE].w; }
static int button_scale(void) { int k = (int)lroundf(3 * S); return k < 1 ? 1 : k; }
static void button_box(int i, int *x, int *y, int *w, int *h) {   /* 0 Play, 1 Levels, 2 Credits, 3 Back */
    static const int which[] = { SP_PLAY, SP_LEVELS, SP_CREDITS_BUTTON, SP_BACK };
    int k = button_scale();
    *w = spr[which[i]].w * k; *h = spr[which[i]].h * k;
    *x = (c->w - *w) / 2;
    *y = i == 3 ? c->h - *h - px(110) : (int)(title_h() + px(110 + 150 * i));
}
static int level_cols(void) {
    int cols = (int)((c->w - px(80)) / (float)px(176));
    if (cols > nlevels) cols = nlevels;
    return cols < 1 ? 1 : cols;
}
static void level_box(int i, int *x, int *y, int *size) {
    int cols = level_cols(), step = px(176), row = i / cols, in_row = nlevels - row * cols < cols ? nlevels - row * cols : cols;
    *size = px(150);
    *x = (c->w - (in_row * step - (step - *size))) / 2 + (i % cols) * step;
    *y = (int)(title_h() + px(70)) + row * step;
}

static double flash_until;                            /* a chosen button lights up briefly first, as in the original */
static void draw_button(int i, int sprite, bool selected) {
    int x, y, w, h;
    button_box(i, &x, &y, &w, &h);
    blit(c, &spr[sprite], x + w / 2.0f, y + h / 2.0f, button_scale(), button_scale(), 0, 1, false);
    if (selected) {
        fill_rect(c, x, y, w, h, WHITE, now() < flash_until ? .67f : .39f);
        outline(c, x - px(8), y - px(8), w + px(16), h + px(16), px(5), WHITE, 1);
    }
}

static void paint_menu(void) {
    static Image back;                                /* the backdrop and title, drawn once */
    static int back_of = -1;
    float th = title_h();
    int kind = screen == CREDITS;
    if (back.w == c->w && back.h == c->h && back_of == kind) {
        memcpy(c->px, back.px, (size_t)c->w * c->h * 4);
        goto buttons;
    }
    if (kind) {
        const Sprite *s = &spr[SP_CREDITS];
        float k = fminf((c->h - th) / s->h, (float)c->w / s->w);
        fill_rect(c, 0, 0, c->w, c->h, OLIVE, 1);
        blit(c, s, c->w / 2.0f, th + s->h * k / 2, k, k, 0, 1, true);
    } else {
        const Sprite *s = &spr[SP_BACKGROUND];
        blit(c, s, c->w / 2.0f, c->h / 2.0f, (float)c->w / s->w, (float)c->h / s->h, 0, 1, true);
    }
    blit(c, &spr[SP_TITLE], c->w / 2.0f, th / 2, (float)c->w / spr[SP_TITLE].w, (float)c->w / spr[SP_TITLE].w, 0, 1, true);
    if (back.w != c->w || back.h != c->h) { free(back.px); back.w = c->w; back.h = c->h; back.px = malloc((size_t)c->w * c->h * 4); }
    memcpy(back.px, c->px, (size_t)c->w * c->h * 4);
    back_of = kind;
buttons:

    if (screen == MAIN) {
        draw_button(0, SP_PLAY, sel == 0);
        draw_button(1, SP_LEVELS, sel == 1);
        draw_button(2, SP_CREDITS_BUTTON, sel == 2);
        static const char *const k[] = { "A", "Choose", "Select", "Quit" };
        hints(k, 2, false);
    } else {
        if (screen == LEVELS)
            for (int i = 0; i < nlevels; i++) {
                int x, y, z;
                char b[16];
                level_box(i, &x, &y, &z);
                float a = i > unlocked ? .4f : 1;
                fill_rect(c, x, y, z, z, 0x524957, a);
                outline(c, x, y, z, z, px(4), 0xd7cfd7, a);
                snprintf(b, sizeof b, "%d", i + 1);
                draw_text(c, REGULAR, px(76), x + (z - text_width(REGULAR, px(76), b)) / 2, y + z / 2 + px(27), b, WHITE, a, 0);
                if (i == level_sel) {
                    fill_rect(c, x, y, z, z, WHITE, now() < flash_until ? .67f : .39f);
                    outline(c, x - px(8), y - px(8), z + px(16), z + px(16), px(5), WHITE, 1);
                }
            }
        draw_button(3, SP_BACK, screen == CREDITS || level_sel < 0);
        static const char *const k[] = { "A", "Choose", "B", "Back" };
        hints(k, 2, false);
    }
}

static void paint(void) {
    c = display_canvas();
    S = fminf(c->h / 1080.0f, c->w / 1920.0f);
    if (screen == PLAYING) paint_game(); else paint_menu();
    if (now() < toast_until) {
        int z = px(34), w = text_width(BOLD, z, toast) + px(64);
        round_rect(c, (c->w - w) / 2.0f, c->h - px(260), w, px(72), px(36), DARK, 1);
        draw_text(c, BOLD, z, (c->w - w) / 2 + px(32), c->h - px(212), toast, AMBER, 1, 0);
    }
    display_present();
}

/* ---------- buttons ---------- */
static int chosen = -1;                               /* what the flashing button will do */
static void choose(int what) { chosen = what; flash_until = now() + .12; dirty = true; }

static void act(void) {
    int what = chosen;
    chosen = -1;
    dirty = true;
    if (screen == MAIN) {
        if (what == 0) { restart(); screen = PLAYING; }
        else if (what == 1) { screen = LEVELS; level_sel = level; }
        else if (what == 2) screen = CREDITS;
    } else if (screen == LEVELS && what >= 0) { level = what; restart(); screen = PLAYING; }
    else { sel = screen == CREDITS ? 2 : 1; screen = MAIN; }
}

static void menu_input(unsigned p) {
    if (chosen != -1 || !p) return;
    dirty = true;
    if (screen == MAIN) {
        if (p & P_UP) sel = (sel + 2) % 3;
        if (p & P_DOWN) sel = (sel + 1) % 3;
        if (p & (P_A | P_START)) choose(sel);
        if (p & P_SELECT) quit = 1;
    } else if (screen == CREDITS) {
        if (p & (P_A | P_B)) choose(-2);
    } else {
        int cols = level_cols();
        if (p & P_B) { sel = 1; screen = MAIN; return; }
        if (level_sel < 0) {
            if (p & P_UP) level_sel = (nlevels - 1) / cols * cols;
            if (p & P_A) choose(-2);
            return;
        }
        if (p & P_LEFT && level_sel > 0) level_sel--;
        if (p & P_RIGHT && level_sel < nlevels - 1) level_sel++;
        if (p & P_UP && level_sel >= cols) level_sel -= cols;
        if (p & P_DOWN) level_sel = level_sel + cols < nlevels ? level_sel + cols : -1;
        if (p & (P_A | P_START)) {
            char b[80];
            if (level_sel <= unlocked) choose(level_sel);
            else { snprintf(b, sizeof b, "Finish level %d first", unlocked + 1); say(b); }
        }
    }
}

static void game_input(unsigned p, unsigned held, float sx, float sy, float dt) {
    static float turning;
    if (p & P_A) kick();
    if (p & P_B) restart();
    if (p & (P_START | P_SELECT)) { level_sel = level; to_menu(); return; }
    if (sx * sx + sy * sy > .25f) aim = atan2f(sy, sx);
    int dir = (held & P_RIGHT ? 1 : 0) - (held & P_LEFT ? 1 : 0);
    if (dir) {                                        /* the D-pad turns the aim: slowly at first, for precision */
        if (p & (P_LEFT | P_RIGHT)) aim += dir * .0175f;
        turning += dt;
        aim += dir * (turning < .35f ? .45f : 1.9f) * dt;
    } else turning = 0;
    if (p & (P_L | P_R)) aim = (roundf(aim / (PI / 4)) + (p & P_R ? 1 : -1)) * (PI / 4);   /* eighth turns */
}

int main(void) {
    struct sigaction sa = { .sa_handler = on_term };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    draw_init();
    for (int i = 0; i < NSPRITES; i++) if (!load_sprite(sprite_files[i], &spr[i])) return 1;
    load_levels();
    if (!nlevels) { fprintf(stderr, "no levels found in levels/\n"); return 1; }
    load_progress();
    level_sel = level;
    sound_start(sound_names, sizeof sound_names / sizeof *sound_names);

    double prev = now(), acc = 0, next_check = 0, next_open = 0, give_up = now() + 30;
    unsigned before = ~0u;                            /* ignore buttons still held from the launcher */
    while (!quit) {
        float sx, sy;
        bool busy = screen == PLAYING || chosen != -1 || now() < toast_until + .1;
        input_poll(busy ? 0 : 50);
        unsigned held = read_pads(&sx, &sy), p = held & ~before;
        before = held;
        double t = now(), dt = fmin(t - prev, .1);
        prev = t;
        if (screen == PLAYING) {
            game_input(p, held, sx, sy, (float)dt);
            for (acc += dt; acc >= 1 / 60.0 && screen == PLAYING; acc -= 1 / 60.0) step();
        } else {
            acc = 0;
            menu_input(p);
            if (chosen != -1 && t >= flash_until) act();
        }

        if (t >= next_check) {
            next_check = t + 1;
            if (display_is_open() && !display_check()) display_close();
        }
        if (!display_is_open()) {
            if (t >= next_open) {
                next_open = t + 1;
                if (display_open()) { dirty = layer_dirty = true; give_up = 1e18; }
                else if (t > give_up) { fprintf(stderr, "No screen is available.\n"); return 1; }
            }
            if (!display_is_open()) { usleep(10000); continue; }
        }
        if (dirty || busy) { dirty = false; paint(); }
    }
    display_close();
    return 0;
}
