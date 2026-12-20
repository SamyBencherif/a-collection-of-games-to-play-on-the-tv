#include "launcher.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define BITS(n) (((n) + 63) / 64)
#define HAS(a, b) ((a)[(b) / 64] >> ((b) % 64) & 1)
enum { MAX_DEV = 32 };

typedef struct {
    int fd, num;
    bool pad, swap_ab;
    struct input_absinfo ax[2];
    unsigned keys, hat, stick;
} Dev;
static Dev devs[MAX_DEV];
static int ndevs;
static unsigned last, pressed;
static double next_scan;
static uint64_t ignored[4];             /* event numbers that are neither pad nor keyboard */

double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static unsigned map_key(const Dev *d, int code) {
    switch (code) {
    /* Pads that follow the Linux gamepad layout (Xbox, PlayStation, Switch, most others) */
    case BTN_SOUTH: return d->swap_ab ? IN_B : IN_A;
    case BTN_EAST: return d->swap_ab ? IN_A : IN_B;
    case BTN_C: case BTN_NORTH: case BTN_WEST: case BTN_Z: return IN_A;
    case BTN_TL: return IN_L;
    case BTN_TR: return IN_R;
    case BTN_SELECT: return IN_SELECT;
    case BTN_START: return IN_START;
    case BTN_MODE: return IN_GUIDE;
    case BTN_DPAD_UP: return IN_UP;
    case BTN_DPAD_DOWN: return IN_DOWN;
    case BTN_DPAD_LEFT: return IN_LEFT;
    case BTN_DPAD_RIGHT: return IN_RIGHT;
    /* Plain USB pads that only number their buttons */
    case BTN_TRIGGER: case BTN_THUMB2: case BTN_TOP: return IN_A;
    case BTN_THUMB: return IN_B;
    case BTN_TOP2: return IN_L;
    case BTN_PINKIE: return IN_R;
    case BTN_BASE3: return IN_SELECT;
    case BTN_BASE4: return IN_START;
    /* A keyboard, handy while setting up */
    case KEY_UP: return IN_UP;
    case KEY_DOWN: return IN_DOWN;
    case KEY_LEFT: return IN_LEFT;
    case KEY_RIGHT: return IN_RIGHT;
    case KEY_ENTER: case KEY_OK: case KEY_SELECT: return IN_A;
    case KEY_ESC: case KEY_BACK: return IN_B;
    case KEY_F1: return IN_START;
    }
    return 0;
}

static unsigned axis(unsigned cur, const struct input_absinfo *a, int v, unsigned neg, unsigned pos) {
    float half = (a->maximum - a->minimum) / 2.0f;
    if (half <= 0) return cur;
    float t = (v - a->minimum) / half - 1;
    /* Separate press and release points so a worn stick does not flicker */
    float lo = cur & neg ? -0.4f : -0.6f, hi = cur & pos ? 0.4f : 0.6f;
    cur &= ~(neg | pos);
    return cur | (t < lo ? neg : t > hi ? pos : 0);
}

static void read_keys(Dev *d) {
    uint64_t st[BITS(KEY_CNT)] = {0};
    d->keys = 0;
    if (ioctl(d->fd, EVIOCGKEY(sizeof st), st) < 0) return;
    for (int c = 0; c < KEY_CNT; c++)
        if (HAS(st, c)) d->keys |= map_key(d, c);
}

static void scan(void) {
    DIR *dir = opendir("/dev/input");
    uint64_t seen[4] = {0};
    if (!dir) return;
    for (struct dirent *e; (e = readdir(dir));) {
        int num;
        char p[64];
        if (sscanf(e->d_name, "event%d", &num) != 1 || num < 0 || num > 255) continue;
        seen[num / 64] |= 1ull << num % 64;
        if (HAS(ignored, num) || ndevs == MAX_DEV) continue;
        bool open_already = false;
        for (int i = 0; i < ndevs; i++) open_already |= devs[i].num == num;
        if (open_already) continue;
        snprintf(p, sizeof p, "/dev/input/event%d", num);
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;                         /* permissions may still be settling */
        uint64_t key[BITS(KEY_CNT)] = {0}, abs[BITS(ABS_CNT)] = {0};
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof key), key);
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs);
        bool buttons = HAS(key, BTN_SOUTH) || HAS(key, BTN_TRIGGER) || HAS(key, BTN_DPAD_UP);
        bool pad = buttons && (HAS(abs, ABS_X) || HAS(abs, ABS_HAT0X) || HAS(key, BTN_DPAD_UP));
        bool kbd = HAS(key, KEY_LEFT) && (HAS(key, KEY_ENTER) || HAS(key, KEY_OK) || HAS(key, KEY_SELECT));
        if (!pad && !kbd) {
            ignored[num / 64] |= 1ull << num % 64;
            close(fd);
            continue;
        }
        Dev *d = &devs[ndevs++];
        memset(d, 0, sizeof *d);
        d->fd = fd; d->num = num; d->pad = pad;
        struct input_id id = {0};
        ioctl(fd, EVIOCGID, &id);
        /* Nintendo's A sits on the right; its driver reports it by position */
        d->swap_ab = id.vendor == 0x057e;
        for (int i = 0; i < 2; i++)
            if (HAS(abs, ABS_X + i)) ioctl(fd, EVIOCGABS(ABS_X + i), &d->ax[i]);
        read_keys(d);
        last |= d->keys;                              /* a button held while plugging in is not a press */
    }
    closedir(dir);
    for (int i = 0; i < 4; i++) ignored[i] &= seen[i]; /* numbers get reused after unplugging */
}

static bool drain(Dev *d) {
    struct input_event ev[64];
    ssize_t n;
    while ((n = read(d->fd, ev, sizeof ev)) > 0) {
        for (size_t i = 0; i < n / sizeof *ev; i++) {
            int c = ev[i].code, v = ev[i].value;
            if (ev[i].type == EV_SYN && c == SYN_DROPPED) { read_keys(d); d->hat = d->stick = 0; }
            else if (ev[i].type == EV_KEY) {
                unsigned m = map_key(d, c);
                if (v == 1) d->keys |= m; else if (v == 0) d->keys &= ~m;
            } else if (ev[i].type == EV_ABS && d->pad) {
                if (c == ABS_X) d->stick = axis(d->stick, &d->ax[0], v, IN_LEFT, IN_RIGHT);
                else if (c == ABS_Y) d->stick = axis(d->stick, &d->ax[1], v, IN_UP, IN_DOWN);
                else if (c == ABS_HAT0X) d->hat = (d->hat & ~(IN_LEFT | IN_RIGHT)) | (v < 0 ? IN_LEFT : v > 0 ? IN_RIGHT : 0);
                else if (c == ABS_HAT0Y) d->hat = (d->hat & ~(IN_UP | IN_DOWN)) | (v < 0 ? IN_UP : v > 0 ? IN_DOWN : 0);
            }
            unsigned h = input_held();
            pressed |= h & ~last;
            last = h;
        }
    }
    return n < 0 && (errno == EAGAIN || errno == EINTR);
}

void input_poll(int timeout_ms) {
    struct pollfd p[MAX_DEV];
    if (now() >= next_scan) { scan(); next_scan = now() + 1; }
    for (int i = 0; i < ndevs; i++) p[i] = (struct pollfd){ .fd = devs[i].fd, .events = POLLIN };
    int n = ndevs;
    if (poll(p, n, timeout_ms) <= 0) return;
    for (int i = n - 1; i >= 0; i--)
        if (p[i].revents && !drain(&devs[i])) {       /* unplugged */
            close(devs[i].fd);
            devs[i] = devs[--ndevs];
            last = input_held();
        }
}

unsigned input_held(void) {
    unsigned h = 0;
    for (int i = 0; i < ndevs; i++) h |= devs[i].keys | devs[i].hat | devs[i].stick;
    return h;
}
unsigned input_pressed(void) { unsigned p = pressed; pressed = 0; return p; }
int input_pads(void) { int n = 0; for (int i = 0; i < ndevs; i++) n += devs[i].pad; return n; }
