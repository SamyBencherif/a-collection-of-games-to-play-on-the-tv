/* Walk Around: collect the keys on narrow walkways in the dark.
   A port of the raylib game in original-raylib.c to the launcher's screen and gamepad code.
   Everything is drawn by a small software renderer, so no GPU driver is needed, and the
   models and texture are built into the program. */
#include "input.c"                      /* the launcher's gamepad detection; raw state is read from its devices */
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#include "third_party/stb_image.h"

#define EMBED(sym, file) \
    __asm__(".section .rodata\n.balign 16\n" #sym ":\n.incbin \"" file "\"\n" #sym "_end:\n.byte 0\n.previous\n"); \
    extern const unsigned char sym[], sym##_end[]
EMBED(obj_vault, "../../apps/walk-around/src/lockvault.obj");
EMBED(obj_keyhole, "../../apps/walk-around/src/lock.obj");
EMBED(obj_key, "../../apps/walk-around/src/key.obj");
EMBED(png_vault, "../../apps/walk-around/src/lockvault_tex.png");

enum { RW = 960, RH = 540 };            /* the 3D picture, scaled up to the TV */
enum { INK = 0xf4f1ea, DIM = 0xa9adb3, BASE = 0x14181d, PANEL = 0x23282f };
enum { P_A = 1, P_B = 2, P_L = 4, P_R = 8, P_START = 16, P_SELECT = 32,
       P_UP = 64, P_DOWN = 128, P_LEFT = 256, P_RIGHT = 512 };
static const float PI = 3.14159265f, STEP_TIME = 1 / 60.0f;

typedef struct { float x, y, z; } V3;
typedef struct { int n; V3 *p; float (*uv)[2]; } Mesh;       /* n triangles, 3n corners */
static V3 v3(float x, float y, float z) { return (V3){ x, y, z }; }
static V3 sub(V3 a, V3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static V3 cross(V3 a, V3 b) { return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
static float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static V3 norm(V3 a) { float l = sqrtf(dot(a, a)); return l > 0 ? v3(a.x / l, a.y / l, a.z / l) : a; }

/* ---------- the game, as in the original ---------- */
enum { STEP, LOCK, KEY };
typedef struct { V3 pos; int t; uint32_t c; } Thing;
static const uint32_t RED = 0xcd0a2d, BLUE = 0x140ab9, PURPLE = 0x961ecd, GREEN = 0x00ff00;
static const char *level =
    "########J####S##J###\n"
    "#.................#\n"
    "#.................#\n"
    "#.................#\n"
    "#..........D#######\n"
    "c\n"
    "#\n"
    "#\n"
    "#.................E\n"
    "#######A#.........#\n"
    "#.................K\n"
    "#.................#\n"
    "##############L#######S\n"
    "#\n"
    "K\n"
    "#\n"
    "A";

enum { MAX_THINGS = 200 };
static Thing things[MAX_THINGS];
static int nthings;
static V3 eye;
static float yaw, pitch;                /* the original's xAngle and yAngle; pitch 0 looks straight up */
static bool dead, has_key, near_key;
static uint32_t key_colour;
static float t;

static void add(int type, uint32_t c, float x, float y, float z) {
    if (nthings < MAX_THINGS) things[nthings++] = (Thing){ v3(x, y, z), type, c };
}

static void load_level(void) {
    int x = 0, y = 0, cx = 0, cy = 0;
    nthings = 0;
    for (const char *s = level; *s; s++) {            /* find the start, 'c' */
        if (*s == 'c') { cx = x; cy = y; }
        x++;
        if (*s == '\n') { x = 0; y++; }
    }
    x = y = 0;
    for (const char *s = level; *s; s++) {
        float px = 2.0f * (x - cx), pz = 2.0f * (y - cy);
        if (*s != '\n' && *s != '.') add(STEP, 0, px, -0.5f, pz);   /* floor under every letter */
        switch (*s) {
        case 'J': add(LOCK, RED, px, 0, pz); break;
        case 'K': add(LOCK, BLUE, px, 0, pz); break;
        case 'L': add(LOCK, PURPLE, px, 0, pz); break;
        case 'A': add(KEY, RED, px, 0, pz); break;
        case 'S': add(KEY, BLUE, px, 0, pz); break;
        case 'D': add(KEY, PURPLE, px, 0, pz); break;
        case 'E': add(KEY, GREEN, px, 0, pz); break;
        }
        x++;
        if (*s == '\n') { x = 0; y++; }
    }
}

static void start_over(void) {
    load_level();
    eye = v3(0, 2, 0);
    yaw = -PI / 2;                      /* facing up the first walkway */
    pitch = PI / 2;                     /* level; the original began looking at the sky */
    dead = has_key = near_key = false;
    t = 0;
}

static void remove_thing(int i) { memmove(&things[i], &things[i + 1], (nthings - i - 1) * sizeof *things); nthings--; }
static V3 forward(void) { return v3(sinf(pitch) * cosf(yaw), cosf(pitch), sinf(pitch) * sinf(yaw)); }

/* One sixtieth of a second. walk and strafe are -1..1; take = the pick-up button was pressed. */
static void step(float walk, float strafe, bool take) {
    bool grounded = false;
    near_key = false;
    t += STEP_TIME;
    for (int i = 0; i < nthings; i++) {
        Thing *o = &things[i];
        /* A hair wider than the original's 1, which let you fall through the seam between two tiles */
        if (fabsf(eye.x - o->pos.x) >= 1.001f || fabsf(eye.z - o->pos.z) >= 1.001f) continue;
        grounded = true;                /* everything stands on floor */
        if (o->t == KEY) {
            near_key = true;
            if (take) {
                take = false;
                if (has_key) { uint32_t c = key_colour; key_colour = o->c; o->c = c; }
                else { has_key = true; key_colour = o->c; remove_thing(i--); continue; }
            }
        } else if (o->t == LOCK) {
            if (has_key && key_colour == o->c) { has_key = false; remove_thing(i--); continue; }
            V3 d = sub(eye, o->pos);    /* push the player back */
            eye.x += d.x; eye.z += d.z;
        }
    }
    if (!grounded || dead) { eye.y -= .1f; dead = true; }
    if (eye.y > 2) eye.y -= .1f;
    if (eye.y < -6) { dead = false; eye = v3(0, 10, 0); }       /* fell: start again from the sky */

    float s = .1f;                      /* the original's walking speed, a tenth of a unit a frame */
    eye.x += s * (walk * cosf(yaw) - strafe * sinf(yaw));
    eye.z += s * (walk * sinf(yaw) + strafe * cosf(yaw));
}

/* ---------- models ---------- */
static Mesh load_obj(const char *src) {
    int nv = 0, nt = 0, nf = 0;
    for (const char *s = src; *s; s = strchr(s, '\n') ? strchr(s, '\n') + 1 : s + strlen(s)) {
        if (!strncmp(s, "v ", 2)) nv++;
        else if (!strncmp(s, "vt ", 3)) nt++;
        else if (!strncmp(s, "f ", 2)) {
            int corners = 0;
            for (const char *p = s + 1; *p && *p != '\n'; p++) if (p[-1] == ' ' && *p != ' ') corners++;
            nf += corners > 2 ? corners - 2 : 0;
        }
    }
    V3 *v = calloc(nv + 1, sizeof *v);
    float (*vt)[2] = calloc(nt + 1, sizeof *vt);
    Mesh m = { 0, calloc(nf * 3 + 1, sizeof(V3)), calloc(nf * 3 + 1, sizeof *m.uv) };
    int iv = 0, it = 0;
    for (const char *s = src; *s; s = strchr(s, '\n') ? strchr(s, '\n') + 1 : s + strlen(s)) {
        char *e;
        if (!strncmp(s, "v ", 2)) {
            v[iv].x = strtof(s + 2, &e); v[iv].y = strtof(e, &e); v[iv].z = strtof(e, &e); iv++;
        } else if (!strncmp(s, "vt ", 3)) {
            vt[it][0] = strtof(s + 3, &e); vt[it][1] = 1 - strtof(e, &e); it++;     /* raylib flips v */
        } else if (!strncmp(s, "f ", 2)) {
            int pi[64], ti[64], k = 0;
            const char *p = s + 2;
            while (k < 64) {
                while (*p == ' ') p++;
                if (*p < '0' && *p != '-') break;
                long a = strtol(p, &e, 10), b = 0;
                if (e == p) break;
                p = e;
                if (*p == '/') { p++; if (*p != '/') { b = strtol(p, &e, 10); p = e; } }
                while (*p && *p != ' ' && *p != '\n' && *p != '\r') p++;   /* normal index, unused */
                pi[k] = a < 0 ? iv + a : a - 1;
                ti[k] = b < 0 ? it + b : b - 1;
                k++;
            }
            for (int j = 2; j < k && m.n < nf; j++) {
                int c[3] = { 0, j - 1, j };
                for (int q = 0; q < 3; q++) {
                    int a = pi[c[q]], b = ti[c[q]];
                    m.p[m.n * 3 + q] = a >= 0 && a < iv ? v[a] : v3(0, 0, 0);
                    m.uv[m.n * 3 + q][0] = b >= 0 && b < it ? vt[b][0] : 0;
                    m.uv[m.n * 3 + q][1] = b >= 0 && b < it ? vt[b][1] : 0;
                }
                m.n++;
            }
        }
    }
    free(v); free(vt);
    return m;
}

static Mesh vault, keyhole, key, cube;
static Image vault_tex;

static void make_cube(void) {
    static const int faces[6][4][3] = {
        { {0,1,1}, {1,1,1}, {1,1,0}, {0,1,0} }, { {0,0,0}, {1,0,0}, {1,0,1}, {0,0,1} },
        { {0,0,1}, {1,0,1}, {1,1,1}, {0,1,1} }, { {1,0,0}, {0,0,0}, {0,1,0}, {1,1,0} },
        { {1,0,1}, {1,0,0}, {1,1,0}, {1,1,1} }, { {0,0,0}, {0,0,1}, {0,1,1}, {0,1,0} },
    };
    cube.n = 12;
    cube.p = calloc(36, sizeof *cube.p);
    cube.uv = calloc(36, sizeof *cube.uv);
    for (int f = 0; f < 6; f++)
        for (int h = 0; h < 2; h++)
            for (int q = 0; q < 3; q++) {
                const int *c = faces[f][h ? (q ? q + 1 : 0) : q];
                cube.p[(f * 2 + h) * 3 + q] = v3(c[0] - .5f, c[1] - .5f, c[2] - .5f);
            }
    for (int i = 0; i < cube.n; i++) {               /* every face turned outwards */
        V3 *p = &cube.p[i * 3], mid = v3(p[0].x + p[1].x + p[2].x, p[0].y + p[1].y + p[2].y, p[0].z + p[1].z + p[2].z);
        if (dot(cross(sub(p[1], p[0]), sub(p[2], p[0])), mid) < 0) { V3 s = p[1]; p[1] = p[2]; p[2] = s; }
    }
}

static void load_models(void) {
    vault = load_obj((const char *)obj_vault);
    keyhole = load_obj((const char *)obj_keyhole);
    key = load_obj((const char *)obj_key);
    make_cube();
    int w, h, ch;
    unsigned char *px = stbi_load_from_memory(png_vault, (int)(png_vault_end - png_vault), &w, &h, &ch, 4);
    if (px) {
        vault_tex = (Image){ w, h, malloc((size_t)w * h * 4) };
        for (int i = 0; i < w * h; i++) vault_tex.px[i] = px[i * 4] << 16 | px[i * 4 + 1] << 8 | px[i * 4 + 2];
        stbi_image_free(px);
    }
}

/* ---------- drawing ---------- */
static uint32_t frame[RW * RH];
static float depth[RW * RH];            /* 1 / distance; 0 is nothing */
static V3 cam_r, cam_u, cam_f;
static float focal;
static const float NEAR = .01f;

typedef struct { float x, y, z, u, v; } Vert;   /* view space */
typedef struct { float x, y, w, u, v; } Px;     /* screen; u and v already divided by distance */

static void raster(Px a, Px b, Px c, const Image *tex, uint32_t colour, const int mul[3]) {
    float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
    if (fabsf(area) < 1e-6f) return;
    float inv = 1 / area;
    int x0 = (int)fmaxf(0, floorf(fminf(a.x, fminf(b.x, c.x)))), x1 = (int)fminf(RW - 1, ceilf(fmaxf(a.x, fmaxf(b.x, c.x))));
    int y0 = (int)fmaxf(0, floorf(fminf(a.y, fminf(b.y, c.y)))), y1 = (int)fminf(RH - 1, ceilf(fmaxf(a.y, fmaxf(b.y, c.y))));
    /* weights of a and b change by these amounts per pixel */
    float ax = (b.y - c.y) * inv, bx = (c.y - a.y) * inv;
    for (int y = y0; y <= y1; y++) {
        float py = y + .5f, px = x0 + .5f;
        float wa = ((b.x - px) * (c.y - py) - (c.x - px) * (b.y - py)) * inv;
        float wb = ((c.x - px) * (a.y - py) - (a.x - px) * (c.y - py)) * inv;
        for (int x = x0; x <= x1; x++, wa += ax, wb += bx) {
            float wc = 1 - wa - wb;
            if (wa < 0 || wb < 0 || wc < 0) continue;
            float w = wa * a.w + wb * b.w + wc * c.w;
            int i = y * RW + x;
            if (w <= depth[i]) continue;
            depth[i] = w;
            if (!tex) { frame[i] = colour; continue; }
            float u = (wa * a.u + wb * b.u + wc * c.u) / w, v = (wa * a.v + wb * b.v + wc * c.v) / w;
            int tx = (int)floorf(u * tex->w) % tex->w, ty = (int)floorf(v * tex->h) % tex->h;
            if (tx < 0) tx += tex->w;
            if (ty < 0) ty += tex->h;
            uint32_t p = tex->px[ty * tex->w + tx];
            frame[i] = ((p >> 16 & 255) * mul[0] >> 8) << 16 | ((p >> 8 & 255) * mul[1] >> 8) << 8 | ((p & 255) * mul[2] >> 8);
        }
    }
}

static Px project(Vert p) {
    float w = 1 / p.z;
    return (Px){ RW / 2.0f + p.x * focal * w, RH / 2.0f - p.y * focal * w, w, p.u * w, p.v * w };
}

/* One triangle in the world. Back faces are skipped, as raylib does, and anything
   closer than the near plane is cut off. */
static void triangle(const V3 w[3], const float (*uv)[2], const Image *tex, uint32_t colour, const int mul[3]) {
    if (dot(cross(sub(w[1], w[0]), sub(w[2], w[0])), sub(w[0], eye)) >= 0) return;
    Vert in[3], out[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        V3 d = sub(w[i], eye);
        in[i] = (Vert){ dot(d, cam_r), dot(d, cam_u), dot(d, cam_f), uv ? uv[i][0] : 0, uv ? uv[i][1] : 0 };
    }
    for (int i = 0; i < 3; i++) {
        Vert a = in[i], b = in[(i + 1) % 3];
        if (a.z >= NEAR) out[n++] = a;
        if ((a.z >= NEAR) != (b.z >= NEAR)) {
            float k = (NEAR - a.z) / (b.z - a.z);
            out[n++] = (Vert){ a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, NEAR, a.u + (b.u - a.u) * k, a.v + (b.v - a.v) * k };
        }
    }
    if (n < 3) return;
    Px p[4];
    for (int i = 0; i < n; i++) p[i] = project(out[i]);
    for (int i = 2; i < n; i++) raster(p[0], p[i - 1], p[i], tex, colour, mul);
}

static int clamp255(float v) { return v < 0 ? 0 : v > 255 ? 255 : (int)v; }
/* raylib's lit(): a colour times a brightness, kept to 0..255 */
static uint32_t lit(uint32_t c, float b) {
    return clamp255((c >> 16 & 255) * b) << 16 | clamp255((c >> 8 & 255) * b) << 8 | clamp255((c & 255) * b);
}

/* Draws a mesh scaled, turned about the vertical (degrees, as raylib) and moved.
   material multiplies the tint, like the colour from an .mtl file. */
static void draw_mesh(const Mesh *m, V3 at, float degrees, V3 scale, uint32_t tint, float material, const Image *tex) {
    float a = degrees * PI / 180, ca = cosf(a), sa = sinf(a);
    int mul[3] = { (int)((tint >> 16 & 255) * material * 256 / 255), (int)((tint >> 8 & 255) * material * 256 / 255),
                   (int)((tint & 255) * material * 256 / 255) };
    uint32_t flat = lit(tint, material);
    for (int i = 0; i < m->n; i++) {
        V3 w[3];
        for (int q = 0; q < 3; q++) {
            V3 p = m->p[i * 3 + q];
            p = v3(p.x * scale.x, p.y * scale.y, p.z * scale.z);
            w[q] = v3(at.x + ca * p.x + sa * p.z, at.y + p.y, at.z - sa * p.x + ca * p.z);
        }
        triangle(w, (const float (*)[2])&m->uv[i * 3], tex && tex->px ? tex : NULL, flat, mul);
    }
}

static void render(void) {
    memset(frame, 0, sizeof frame);
    memset(depth, 0, sizeof depth);
    cam_f = norm(forward());
    cam_r = norm(cross(cam_f, v3(0, 1, 0)));
    cam_u = cross(cam_r, cam_f);
    focal = RH / 2.0f / tanf(30 * PI / 180);          /* raylib camera: 60 degrees top to bottom */
    for (int i = 0; i < nthings; i++) {
        const Thing *o = &things[i];
        V3 d = sub(eye, o->pos);
        float b = fmaxf(0, 1 - sqrtf(dot(d, d)) / 8);   /* things fade into the dark */
        if (o->t == STEP) {
            draw_mesh(&cube, o->pos, 0, v3(2, 1, 2), 0xcccc8c, b, NULL);
        } else if (o->t == LOCK) {
            int turn = (int)(-atan2f(eye.z - o->pos.z, eye.x - o->pos.x) / (PI / 2 - .1f));   /* faces you, a quarter turn at a time */
            draw_mesh(&vault, o->pos, 90.0f * turn, v3(1.4f, 1.4f, 1.4f), lit(0xffffff, b), 204 / 255.0f, &vault_tex);
            draw_mesh(&keyhole, o->pos, 90.0f * turn, v3(1.4f, 1.4f, 1.4f), lit(o->c, .2f + b), 1, NULL);
        } else {
            draw_mesh(&key, o->pos, 180 * t, v3(.25f, .25f, .25f), lit(o->c, b), 1, NULL);
        }
    }
    if (has_key) {                      /* held in front of you, a little to the right */
        V3 f = forward();
        V3 at = v3(eye.x + f.x - .4f * sinf(pitch) * sinf(yaw), eye.y + f.y, eye.z + f.z + .4f * sinf(pitch) * cosf(yaw));
        draw_mesh(&key, at, -180 * yaw / PI - 50, v3(.1f, .1f, .1f), lit(key_colour, .8f), 1, NULL);
    }
}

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

static void stick(int fd, int cx, int cy, float *x, float *y) {
    float ax = axis_of(fd, cx), ay = axis_of(fd, cy), m = sqrtf(ax * ax + ay * ay);
    if (m < 0.18f) return;                           /* dead zone, then gentle near the centre */
    float k = (fminf(m, 1) - 0.18f) / 0.82f;
    k = (0.3f * k + 0.7f * k * k) / m;
    *x += ax * k; *y += ay * k;
}

/* Buttons held, the left stick (walking) and the right stick (looking). A keyboard works too:
   WASD walks, the arrows look, E or Enter picks up, Esc is the menu. */
static unsigned read_pads(float *mx, float *my, float *lx, float *ly) {
    unsigned held = 0;
    *mx = *my = *lx = *ly = 0;
    for (int i = 0; i < ndevs; i++) {
        Dev *d = &devs[i];
        uint64_t key[BITS(KEY_CNT)] = {0}, abs[BITS(ABS_CNT)] = {0};
        ioctl(d->fd, EVIOCGKEY(sizeof key), key);
        if (!d->pad) {
            *mx += HAS(key, KEY_D) - HAS(key, KEY_A);
            *my += HAS(key, KEY_S) - HAS(key, KEY_W);
            *lx += HAS(key, KEY_RIGHT) - HAS(key, KEY_LEFT);
            *ly += HAS(key, KEY_DOWN) - HAS(key, KEY_UP);
            if (HAS(key, KEY_E) || HAS(key, KEY_ENTER) || HAS(key, KEY_SPACE)) held |= P_A;
            if (HAS(key, KEY_ESC) || HAS(key, KEY_F1)) held |= P_START;
            if (HAS(key, KEY_BACKSPACE)) held |= P_B;
            if (HAS(key, KEY_UP)) held |= P_UP;
            if (HAS(key, KEY_DOWN)) held |= P_DOWN;
            continue;
        }
        ioctl(d->fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
        for (int c = BTN_JOYSTICK; c <= BTN_DPAD_RIGHT; c++)
            if (HAS(key, c)) held |= buttons(d, c);
        if (HAS(abs, ABS_HAT0X)) {
            float h = axis_of(d->fd, ABS_HAT0X), v = axis_of(d->fd, ABS_HAT0Y);
            held |= (h < -.5f ? P_LEFT : h > .5f ? P_RIGHT : 0) | (v < -.5f ? P_UP : v > .5f ? P_DOWN : 0);
        }
        if (HAS(abs, ABS_X) && HAS(abs, ABS_Y)) stick(d->fd, ABS_X, ABS_Y, mx, my);
        /* The right stick is RX/RY on most pads (Z and RZ are then the triggers), else Z/RZ */
        if (HAS(abs, ABS_RX) && HAS(abs, ABS_RY)) stick(d->fd, ABS_RX, ABS_RY, lx, ly);
        else if (HAS(abs, ABS_Z) && HAS(abs, ABS_RZ)) stick(d->fd, ABS_Z, ABS_RZ, lx, ly);
    }
    /* The D-pad walks too, and L and R turn, for pads without a second stick */
    *mx += (held & P_RIGHT ? 1 : 0) - (held & P_LEFT ? 1 : 0);
    *my += (held & P_DOWN ? 1 : 0) - (held & P_UP ? 1 : 0);
    *lx += (held & P_R ? 1 : 0) - (held & P_L ? 1 : 0);
    float m = sqrtf(*mx * *mx + *my * *my), l = sqrtf(*lx * *lx + *ly * *ly);
    if (m > 1) { *mx /= m; *my /= m; }
    if (l > 1) { *lx /= l; *ly /= l; }
    return held;
}

/* ---------- screen ---------- */
static const char *items[] = { "Keep playing", "Start over", "Quit" };
enum { NITEMS = 3 };
static bool paused;
static int menu_sel;
static double started;

static int hint(Image *c, float S, int x, int y, const char *button, const char *what) {
    int size = (int)(24 * S), pad = (int)(12 * S), h = (int)(38 * S), w = text_width(BOLD, size, button) + 2 * pad;
    if (w < h) w = h;
    round_rect(c, x, y - h * .72f, w, h, h / 2.0f, INK, .16f);
    draw_text(c, BOLD, size, x + (w - text_width(BOLD, size, button)) / 2, y, button, INK, 1, 0);
    x += w + (int)(9 * S);
    return x + draw_text(c, REGULAR, size, x, y, what, DIM, 1, 0) + (int)(28 * S);
}

static void paint(Image *c, double now_t) {
    render();
    /* Fit 16:9 inside whatever the TV offers */
    float S = fminf(c->w / (float)RW, c->h / (float)RH);
    int vw = (int)(RW * S), vh = (int)(RH * S), ox = (c->w - vw) / 2, oy = (c->h - vh) / 2;
    static int cols[8192];
    if (vw > 8192) return;
    if (ox || oy) memset(c->px, 0, (size_t)c->w * c->h * 4);
    for (int x = 0; x < vw; x++) cols[x] = (int)((int64_t)x * RW / vw);
    for (int y = 0; y < vh; y++) {
        uint32_t *d = c->px + (size_t)(y + oy) * c->w + ox, *s = frame + (size_t)((int64_t)y * RH / vh) * RW;
        for (int x = 0; x < vw; x++) d[x] = s[cols[x]];
    }

    float T = vh / 1080.0f;                         /* text scale */
    int mx = ox + (int)(64 * T), my = oy + (int)(110 * T), size = (int)(56 * T);
    const char *msg = has_key && key_colour == GREEN ? "You are a winner!"
                    : near_key ? (has_key ? "Press A to swap keys" : "Press A to pick up the key") : NULL;
    if (msg) {
        draw_text(c, BOLD, size, mx + (int)(3 * T), my + (int)(3 * T), msg, 0, .7f, 0);
        draw_text(c, BOLD, size, mx, my, msg, INK, 1, 0);
    }

    float show = paused ? 1 : (float)fmin(1, fmax(0, 9 - (now_t - started)));   /* the controls fade after a while */
    if (!input_pads()) show = 1;
    if (show > 0) {
        int bar = (int)(96 * T), base = oy + vh - bar / 2 + (int)(9 * T), x = ox + (int)(64 * T);
        fill_rect(c, ox, oy + vh - bar, vw, bar, BASE, .85f * show);
        if (!input_pads()) draw_text(c, REGULAR, (int)(28 * T), x, base, "Connect a gamepad to play", 0xf2b84b, 1, 0);
        else if (show > .5f) {
            x = hint(c, T, x, base, "Left stick", "Walk");
            x = hint(c, T, x, base, "Right stick", "Look");
            x = hint(c, T, x, base, "A", "Pick up a key");
            hint(c, T, x, base, "Start", "Menu");
        }
    }

    if (paused) {
        fill_rect(c, ox, oy, vw, vh, 0x0b0d10, .6f);
        int w = (int)(560 * T), row = (int)(88 * T), h = row * NITEMS + (int)(48 * T), bx = ox + (vw - w) / 2, by = oy + (vh - h) / 2;
        round_rect(c, bx, by, w, h, 22 * T, PANEL, 1);
        for (int i = 0; i < NITEMS; i++) {
            int ry = by + (int)(24 * T) + i * row;
            bool on = i == menu_sel;
            if (on) round_rect(c, bx + 24 * T, ry + 5 * T, w - 48 * T, row - 10 * T, 14 * T, INK, 1);
            draw_text(c, on ? BOLD : REGULAR, (int)(34 * T), bx + (int)(56 * T), ry + (int)(56 * T), items[i], on ? BASE : INK, 1, 0);
        }
    }
}

#ifndef WALK_AROUND_NO_MAIN
static volatile sig_atomic_t quit;
static void on_term(int s) { (void)s; quit = 1; }

int main(void) {
    struct sigaction sa = { .sa_handler = on_term };
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    draw_init();
    load_models();
    start_over();
    started = now();

    double prev = now(), next_check = 0, next_open = 0, give_up = now() + 30, spare = 0;
    unsigned before = ~0u;                           /* ignore buttons still held from the launcher */
    bool take = false;
    while (!quit) {
        float mx, my, lx, ly;
        input_poll(0);
        unsigned held = read_pads(&mx, &my, &lx, &ly), p = held & ~before;
        before = held;
        double tn = now();
        float dt = (float)fmin(tn - prev, 0.1);
        prev = tn;

        if (paused) {
            if (p & (P_UP | P_DOWN)) menu_sel = (menu_sel + (p & P_DOWN ? 1 : NITEMS - 1)) % NITEMS;
            if (p & (P_B | P_START) && !(held & P_SELECT)) paused = false;
            else if (p & P_A) {
                paused = false;
                if (menu_sel == 1) { start_over(); started = tn; }
                else if (menu_sel == 2) quit = 1;
            }
            spare = 0;
        } else {
            if (p & P_START && !(held & P_SELECT)) { paused = true; menu_sel = 0; }
            take |= (p & P_A) != 0;
            yaw += lx * 2.6f * dt;
            pitch = fmaxf(.15f, fminf(PI - .15f, pitch + ly * 1.8f * dt));
            for (spare += dt; spare >= STEP_TIME; spare -= STEP_TIME) { step(-my, mx, take); take = false; }
        }

        if (tn >= next_check) {
            next_check = tn + 1;
            if (display_is_open() && !display_check()) display_close();
        }
        if (!display_is_open()) {
            if (tn >= next_open) {
                next_open = tn + 1;
                if (display_open()) give_up = 1e18;
                else if (tn > give_up) { fprintf(stderr, "No screen is available.\n"); return 1; }
            }
            if (!display_is_open()) { usleep(10000); continue; }
        }
        paint(display_canvas(), tn);
        display_present();                           /* waits for the TV, about 60 times a second */
    }
    display_close();
    return 0;
}
#endif
