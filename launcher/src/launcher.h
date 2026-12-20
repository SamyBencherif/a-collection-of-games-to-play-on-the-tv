#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---------- drawing (draw.c) ---------- */
typedef struct { int w, h; uint32_t *px; } Image;            /* 0x00RRGGBB */
enum { REGULAR, BOLD };

void draw_init(void);
void fill_rect(Image *c, int x, int y, int w, int h, uint32_t rgb, float alpha);
void round_rect(Image *c, float x, float y, float w, float h, float r, uint32_t rgb, float alpha);
void round_image(Image *c, const Image *src, float x, float y, float w, float h, float r);
int  text_width(int font, int size, const char *s);
/* Draws one line with its baseline at y; shortens with "…" past max_w (0 = no limit). Returns width. */
int  draw_text(Image *c, int font, int size, int x, int y, const char *s, uint32_t rgb, float alpha, int max_w);
/* Word-wraps; returns the number of lines drawn. */
int  draw_wrapped(Image *c, int font, int size, int x, int y, int line_h, int max_w, int max_lines,
                  const char *s, uint32_t rgb, float alpha);
uint32_t mix(uint32_t a, uint32_t b, float t);
bool load_cover(const char *path, Image *out, int w, int h, uint32_t *average);

/* ---------- apps folder (apps.c) ---------- */
enum { MODE_AUTO, MODE_X11, MODE_KMS, MODE_TERMINAL };
typedef struct {
    char dir[1024], id[256], name[256], desc[2048], run[2048];
    char problem[512];      /* why it cannot start; empty when it can */
    char note[512];         /* something to fix that does not stop it */
    int mode;
    Image cover;
    uint32_t tint;
} App;
typedef struct { App *v; int n; bool present; uint64_t sig; } AppList;

enum { COVER_W = 704, COVER_H = 396 };
uint64_t apps_signature(const char *root, bool *present);    /* cheap change check */
void apps_load(const char *root, AppList *l);
void apps_free(AppList *l);

/* ---------- gamepads (input.c) ---------- */
enum { IN_UP = 1, IN_DOWN = 2, IN_LEFT = 4, IN_RIGHT = 8, IN_A = 16, IN_B = 32,
       IN_START = 64, IN_SELECT = 128, IN_GUIDE = 256, IN_L = 512, IN_R = 1024 };
void input_poll(int timeout_ms);    /* waits for events, picks up newly connected pads */
unsigned input_held(void);
unsigned input_pressed(void);       /* presses since the last call */
int  input_pads(void);
double now(void);

/* ---------- screen (display.c) ---------- */
bool display_open(void);            /* false when no TV is connected yet */
void display_close(void);
bool display_is_open(void);
bool display_check(void);           /* false once the TV has been unplugged */
Image *display_canvas(void);
void display_present(void);

/* ---------- running apps (run.c) ---------- */
typedef struct { bool failed; char title[320]; char body[4096]; } RunResult;
void run_init(void);
void run_app(const App *a, const char *drive, RunResult *r);
void power(bool reboot);
