#include "launcher.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third_party/stb_truetype.h"
#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_MAX_DIMENSIONS 8192
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#include "third_party/stb_image.h"

#define EMBED(sym, file) \
    __asm__(".section .rodata\n.balign 16\n" #sym ":\n.incbin \"" file "\"\n.byte 0\n.previous\n"); \
    extern const unsigned char sym[]
EMBED(font_regular, "fonts/NotoSans-Regular.ttf");
EMBED(font_bold, "fonts/NotoSans-Bold.ttf");

static stbtt_fontinfo fonts[2];

void draw_init(void) {
    if (!stbtt_InitFont(&fonts[0], font_regular, 0) || !stbtt_InitFont(&fonts[1], font_bold, 0)) {
        fprintf(stderr, "built-in fonts are damaged\n");
        exit(1);
    }
}

uint32_t mix(uint32_t a, uint32_t b, float t) {
    int k = (int)(t * 256), rb, g;
    if (k <= 0) return a;
    if (k >= 256) return b;
    rb = (((a & 0xff00ff) * (256 - k) + (b & 0xff00ff) * k) >> 8) & 0xff00ff;
    g = (((a & 0x00ff00) >> 8) * (256 - k) + ((b & 0x00ff00) >> 8) * k) & 0x00ff00;
    return rb | g;
}

void fill_rect(Image *c, int x, int y, int w, int h, uint32_t rgb, float alpha) {
    int x1 = x + w > c->w ? c->w : x + w, y1 = y + h > c->h ? c->h : y + h;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    for (int j = y; j < y1; j++)
        for (int i = x; i < x1; i++) {
            uint32_t *p = &c->px[(size_t)j * c->w + i];
            *p = alpha >= 1 ? rgb : mix(*p, rgb, alpha);
        }
}

/* How much of pixel (px,py) lies inside the rounded rectangle, 0..1. */
static float coverage(float px, float py, float x, float y, float w, float h, float r) {
    float dx = fabsf(px - (x + w / 2)) - (w / 2 - r), dy = fabsf(py - (y + h / 2)) - (h / 2 - r);
    float ox = dx > 0 ? dx : 0, oy = dy > 0 ? dy : 0;
    float inner = dx > dy ? dx : dy;
    float d = (ox > 0 && oy > 0 ? sqrtf(ox * ox + oy * oy) : inner) - r;
    d = 0.5f - d;
    return d < 0 ? 0 : d > 1 ? 1 : d;
}

static void shape(Image *c, const Image *src, float x, float y, float w, float h, float r, uint32_t rgb, float alpha) {
    int x0 = (int)floorf(x), y0 = (int)floorf(y), x1 = (int)ceilf(x + w), y1 = (int)ceilf(y + h);
    if (w < 1 || h < 1) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > c->w) x1 = c->w;
    if (y1 > c->h) y1 = c->h;
    for (int j = y0; j < y1; j++) {
        bool edge_row = j < y + r + 1 || j > y + h - r - 2;
        int fy = 0, sy = 0;
        if (src) {
            float v = (j + 0.5f - y) * src->h / h - 0.5f;
            v = v < 0 ? 0 : v > src->h - 1.001f ? src->h - 1.001f : v;
            sy = (int)v; fy = (int)((v - sy) * 256);
        }
        for (int i = x0; i < x1; i++) {
            float a = alpha;
            if (edge_row || i < x + r + 1 || i > x + w - r - 2)
                a *= coverage(i + 0.5f, j + 0.5f, x, y, w, h, r);
            if (a <= 0) continue;
            uint32_t col = rgb;
            if (src) {
                float u = (i + 0.5f - x) * src->w / w - 0.5f;
                u = u < 0 ? 0 : u > src->w - 1.001f ? src->w - 1.001f : u;
                int sx = (int)u; float fx = u - sx;
                const uint32_t *p = &src->px[(size_t)sy * src->w + sx], *q = p + src->w;
                col = mix(mix(p[0], p[1], fx), mix(q[0], q[1], fx), fy / 256.0f);
            }
            uint32_t *d = &c->px[(size_t)j * c->w + i];
            *d = a >= 1 ? col : mix(*d, col, a);
        }
    }
}

void round_rect(Image *c, float x, float y, float w, float h, float r, uint32_t rgb, float alpha) {
    shape(c, NULL, x, y, w, h, r, rgb, alpha);
}
void round_image(Image *c, const Image *src, float x, float y, float w, float h, float r) {
    shape(c, src, x, y, w, h, r, 0, 1);
}

/* ---------- text ---------- */
typedef struct Glyph { struct Glyph *next; int font, size, cp, w, h, xoff, yoff; float adv; unsigned char *bits; } Glyph;
static Glyph *cache[1024];

static const Glyph *glyph(int font, int size, int cp) {
    unsigned k = ((unsigned)cp * 31 + size * 7 + font) % 1024;
    for (Glyph *g = cache[k]; g; g = g->next)
        if (g->cp == cp && g->size == size && g->font == font) return g;
    Glyph *g = calloc(1, sizeof *g);
    float s = stbtt_ScaleForMappingEmToPixels(&fonts[font], size);
    int adv, lsb;
    stbtt_GetCodepointHMetrics(&fonts[font], cp, &adv, &lsb);
    g->font = font; g->size = size; g->cp = cp; g->adv = adv * s;
    g->bits = stbtt_GetCodepointBitmap(&fonts[font], 0, s, cp, &g->w, &g->h, &g->xoff, &g->yoff);
    g->next = cache[k];
    return cache[k] = g;
}

static int next_cp(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int n = *p < 0x80 ? 0 : *p >= 0xf0 ? 3 : *p >= 0xe0 ? 2 : *p >= 0xc0 ? 1 : -1;
    int cp = n == 0 ? *p : n < 0 ? 0xfffd : *p & (0x3f >> n);
    p++;
    for (; n > 0; n--, p++) {
        if ((*p & 0xc0) != 0x80) { cp = 0xfffd; break; }
        cp = cp << 6 | (*p & 0x3f);
    }
    *s = (const char *)p;
    return cp;
}

static float width_n(int font, int size, const char *s, const char *end) {
    float w = 0;
    while (*s && s < end) w += glyph(font, size, next_cp(&s))->adv;
    return w;
}
int text_width(int font, int size, const char *s) { return (int)ceilf(width_n(font, size, s, s + strlen(s))); }

static float put(Image *c, int font, int size, float x, int y, const char *s, const char *end, uint32_t rgb, float alpha) {
    while (*s && s < end) {
        const Glyph *g = glyph(font, size, next_cp(&s));
        int gx = (int)lroundf(x) + g->xoff, gy = y + g->yoff;
        for (int j = 0; j < g->h; j++) {
            if (gy + j < 0 || gy + j >= c->h) continue;
            for (int i = 0; i < g->w; i++) {
                int b = g->bits[j * g->w + i];
                if (!b || gx + i < 0 || gx + i >= c->w) continue;
                uint32_t *d = &c->px[(size_t)(gy + j) * c->w + gx + i];
                *d = mix(*d, rgb, alpha * b / 255.0f);
            }
        }
        x += g->adv;
    }
    return x;
}

int draw_text(Image *c, int font, int size, int x, int y, const char *s, uint32_t rgb, float alpha, int max_w) {
    const char *end = s + strlen(s);
    if (max_w > 0 && width_n(font, size, s, end) > max_w) {
        float dots = glyph(font, size, 0x2026)->adv, w = 0;
        const char *p = s;
        while (*p) {
            const char *q = p;
            float a = glyph(font, size, next_cp(&q))->adv;
            if (w + a + dots > max_w) break;
            w += a; p = q;
        }
        float e = put(c, font, size, x, y, s, p, rgb, alpha);
        return (int)put(c, font, size, e, y, "…", "…" + 3, rgb, alpha) - x;
    }
    return (int)put(c, font, size, x, y, s, end, rgb, alpha) - x;
}

int draw_wrapped(Image *c, int font, int size, int x, int y, int line_h, int max_w, int max_lines,
                 const char *s, uint32_t rgb, float alpha) {
    int lines = 0;
    while (*s && lines < max_lines) {
        if (lines == max_lines - 1 && !strchr(s, '\n')) {
            draw_text(c, font, size, x, y + lines * line_h, s, rgb, alpha, max_w);
            return lines + 1;
        }
        const char *p = s, *brk = NULL;
        float w = 0;
        while (*p && *p != '\n') {
            const char *q = p;
            if (*p == ' ') brk = p;
            w += glyph(font, size, next_cp(&q))->adv;
            if (w > max_w) break;
            p = q;
        }
        const char *end = p;
        if (*p && *p != '\n' && brk && brk > s) end = brk;
        if (end == s && *p && *p != '\n') next_cp(&end);      /* always make progress */
        put(c, font, size, x, y + lines * line_h, s, end, rgb, alpha);
        lines++;
        s = end;
        if (*s == ' ' || *s == '\n') s++;
    }
    return lines;
}

/* ---------- cover art ---------- */
bool load_cover(const char *path, Image *out, int w, int h, uint32_t *average) {
    int sw, sh, ch;
    unsigned char *s = stbi_load(path, &sw, &sh, &ch, 4);
    if (!s) return false;
    uint64_t sum[4] = {0};
    for (size_t i = 0; i < (size_t)sw * sh; i++) {
        unsigned char *p = s + i * 4;
        for (int k = 0; k < 3; k++) sum[k] += p[k] * p[3];
        sum[3] += p[3];
    }
    if (!sum[3]) sum[3] = 1;
    uint32_t avg = (uint32_t)(sum[0] / sum[3]) << 16 | (uint32_t)(sum[1] / sum[3]) << 8 | (uint32_t)(sum[2] / sum[3]);
    *average = avg;
    uint32_t back = mix(0x10141a, avg, 0.35f);
    /* Wide pictures fill the card; square icons are shown whole with a little room around them. */
    float aspect = (float)sw / sh, sx = (float)sw / w, sy = (float)sh / h, scale;
    if (aspect >= 1.25f) scale = sx < sy ? sx : sy;
    else scale = (sx > sy ? sx : sy) / 0.86f;
    float ox = (sw - w * scale) / 2, oy = (sh - h * scale) / 2;
    out->w = w; out->h = h;
    out->px = malloc((size_t)w * h * 4);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) {
            float ax = ox + i * scale, ay = oy + j * scale;
            int x0 = (int)floorf(ax), y0 = (int)floorf(ay);
            int n = (int)ceilf(scale);
            uint32_t r = 0, g = 0, b = 0, a = 0, cnt = 0;
            for (int v = y0; v < y0 + n; v++)
                for (int u = x0; u < x0 + n; u++, cnt++) {
                    if (u < 0 || v < 0 || u >= sw || v >= sh) continue;
                    unsigned char *p = s + ((size_t)v * sw + u) * 4;
                    r += p[0] * p[3] / 255; g += p[1] * p[3] / 255; b += p[2] * p[3] / 255; a += p[3];
                }
            uint32_t ia = 255 - a / cnt;
            r = r / cnt + (back >> 16 & 255) * ia / 255;
            g = g / cnt + (back >> 8 & 255) * ia / 255;
            b = b / cnt + (back & 255) * ia / 255;
            out->px[(size_t)j * w + i] = (r > 255 ? 255 : r) << 16 | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b);
        }
    stbi_image_free(s);
    return true;
}
