/* Small sound mixer that talks to the kernel's ALSA devices directly, so it needs no sound server
   or library. It plays to every output at once (both HDMI ports and the headphone jack), each on
   its own thread, so an output with nothing connected cannot hold up the others. */
#include "sound.h"
#include <dirent.h>
#include <errno.h>
#include <stdbool.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <sound/asound.h>

enum { MAX_SOUNDS = 16, VOICES = 24, OUTPUTS = 8 };
typedef struct { float *s; int n, rate; } Clip;
typedef struct { const Clip *c; double at; float vol; } Voice;
typedef struct { char path[64]; pthread_mutex_t lock; Voice v[VOICES]; int next; } Output;
static Clip clips[MAX_SOUNDS];
static int nclips, nouts;
static Output outs[OUTPUTS];

static uint32_t le(const unsigned char *p, int n) { uint32_t v = 0; while (n--) v = v << 8 | p[n]; return v; }

static bool load(const char *path, Clip *c) {
    FILE *f = fopen(path, "rb");
    unsigned char h[12], k[8], fmt[16] = {0};
    bool ok = false;
    if (!f) return false;
    if (fread(h, 1, 12, f) == 12 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVE", 4))
        while (!ok && fread(k, 1, 8, f) == 8) {
            uint32_t size = le(k + 4, 4);
            if (!memcmp(k, "fmt ", 4) && size >= 16) {
                if (fread(fmt, 1, 16, f) != 16) break;
                fseek(f, size - 16 + (size & 1), SEEK_CUR);
            } else if (!memcmp(k, "data", 4)) {
                int ch = le(fmt + 2, 2), bits = le(fmt + 14, 2), b = bits / 8;
                if (ch < 1 || ch > 8 || b < 1 || b > 4) break;
                if (size > 16u << 20) size = 16u << 20;
                unsigned char *d = malloc(size + 1);
                size = fread(d, 1, size, f);
                c->rate = le(fmt + 4, 4);
                c->n = size / (ch * b);
                c->s = calloc(c->n + 2, sizeof *c->s);
                for (int i = 0; i < c->n; i++) {
                    for (int j = 0; j < ch; j++) {
                        const unsigned char *p = d + ((size_t)i * ch + j) * b;
                        uint32_t raw = le(p, b);
                        float x;
                        if (le(fmt, 2) == 3 && b == 4) memcpy(&x, &raw, 4);
                        else if (b == 1) x = (raw - 128.0f) / 128;
                        else x = (int32_t)(raw << (32 - 8 * b)) / 2147483648.0f;
                        c->s[i] += x / ch;
                    }
                }
                free(d);
                ok = c->n > 0 && c->rate > 0;
            } else fseek(f, size + (size & 1), SEEK_CUR);
        }
    fclose(f);
    return ok;
}

/* ---------- ALSA, without the library ---------- */
static struct snd_interval *interval(struct snd_pcm_hw_params *p, int n) { return &p->intervals[n - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL]; }
static void mask(struct snd_pcm_hw_params *p, int n, unsigned bit) {
    struct snd_mask *m = &p->masks[n - SNDRV_PCM_HW_PARAM_FIRST_MASK];
    memset(m, 0, sizeof *m);
    m->bits[bit >> 5] = 1u << (bit & 31);
}
static void fix(struct snd_pcm_hw_params *p, int n, unsigned v) {
    *interval(p, n) = (struct snd_interval){ .min = v, .max = v, .integer = 1 };
}

static bool configure(int fd, int format, int rate, bool quick, unsigned *period) {
    struct snd_pcm_hw_params p;
    memset(&p, 0, sizeof p);
    for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK - SNDRV_PCM_HW_PARAM_FIRST_MASK; i++) memset(&p.masks[i], 0xff, sizeof p.masks[i]);
    for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i++) p.intervals[i].max = ~0u;
    p.rmask = ~0u;
    p.info = ~0u;
    mask(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
    mask(&p, SNDRV_PCM_HW_PARAM_FORMAT, format);
    mask(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
    fix(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
    fix(&p, SNDRV_PCM_HW_PARAM_RATE, rate);
    if (quick) {                                     /* about 40 ms from button to sound */
        interval(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE)->min = 240;
        interval(&p, SNDRV_PCM_HW_PARAM_BUFFER_SIZE)->max = 2048;
    }
    if (ioctl(fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p)) return false;
    *period = interval(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE)->min;
    unsigned buffer = interval(&p, SNDRV_PCM_HW_PARAM_BUFFER_SIZE)->min;
    struct snd_pcm_sw_params s = { .period_step = 1, .avail_min = *period, .start_threshold = buffer > *period ? buffer - *period : 1,
                                   .stop_threshold = buffer, .boundary = buffer };
    while (s.boundary * 2 <= 0x3fffffff - buffer) s.boundary *= 2;
    return *period && !ioctl(fd, SNDRV_PCM_IOCTL_SW_PARAMS, &s) && !ioctl(fd, SNDRV_PCM_IOCTL_PREPARE);
}

static void mix_into(Output *o, float *m, unsigned n, int rate) {
    memset(m, 0, n * sizeof *m);
    pthread_mutex_lock(&o->lock);
    for (int i = 0; i < VOICES; i++) {
        Voice *v = &o->v[i];
        if (!v->c) continue;
        double step = (double)v->c->rate / rate;
        for (unsigned k = 0; k < n; k++) {
            int at = (int)v->at;
            if (at >= v->c->n) { v->c = NULL; break; }
            float f = (float)(v->at - at);
            m[k] += (v->c->s[at] * (1 - f) + v->c->s[at + 1] * f) * v->vol;
            v->at += step;
        }
    }
    pthread_mutex_unlock(&o->lock);
    for (unsigned k = 0; k < n; k++) {               /* bend loud moments gently instead of clipping */
        float x = m[k], a = x < 0 ? -x : x;
        if (a > 0.7f) { a = 0.7f + 0.3f * (a - 0.7f) / (a - 0.7f + 0.3f); m[k] = x < 0 ? -a : a; }
    }
}

static void *play(void *arg) {
    Output *o = arg;
    static const int formats[] = { SNDRV_PCM_FORMAT_S16_LE, SNDRV_PCM_FORMAT_S32_LE }, rates[] = { 48000, 44100 };
    for (;; usleep(500000)) {                        /* keep trying: busy now, or a TV plugged in later */
        int fd = open(o->path, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        fcntl(fd, F_SETFL, O_RDWR);
        unsigned period = 0;
        int format = 0, rate = 0;
        for (int i = 0; i < 8 && !rate; i++)
            if (configure(fd, formats[i >> 1 & 1], rates[i & 1], i < 4, &period)) { format = formats[i >> 1 & 1]; rate = rates[i & 1]; }
        if (rate) {
            float *m = malloc(period * sizeof *m);
            int32_t *buf = malloc(period * 2 * sizeof *buf);
            for (;;) {
                mix_into(o, m, period, rate);
                for (unsigned k = 0; k < period; k++) {
                    if (format == SNDRV_PCM_FORMAT_S16_LE) ((int16_t *)buf)[2 * k] = ((int16_t *)buf)[2 * k + 1] = (int16_t)(m[k] * 32767);
                    else buf[2 * k] = buf[2 * k + 1] = (int32_t)(m[k] * 32767) * 65536;
                }
                struct snd_xferi x = { .buf = buf, .frames = period };
                if (ioctl(fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x)) {
                    if (errno == EINTR) continue;
                    if ((errno != EPIPE && errno != ESTRPIPE) || ioctl(fd, SNDRV_PCM_IOCTL_PREPARE)) break;
                }
            }
            free(m); free(buf);
        }
        close(fd);
        pthread_mutex_lock(&o->lock);
        memset(o->v, 0, sizeof o->v);
        pthread_mutex_unlock(&o->lock);
    }
    return NULL;
}

void sound_start(const char *const *names, int count) {
    nclips = count < MAX_SOUNDS ? count : MAX_SOUNDS;
    for (int i = 0; i < nclips; i++) {
        char p[200];
        snprintf(p, sizeof p, "sounds/%s.wav", names[i]);
        if (!load(p, &clips[i])) fprintf(stderr, "could not load %s\n", p);
    }
    DIR *d = opendir("/dev/snd");
    if (!d) { fprintf(stderr, "no sound outputs found\n"); return; }
    for (struct dirent *e; (e = readdir(d)) && nouts < OUTPUTS;) {
        int c, n;
        char kind, after;
        if (sscanf(e->d_name, "pcmC%dD%d%c%c", &c, &n, &kind, &after) != 3 || kind != 'p') continue;
        Output *o = &outs[nouts];
        snprintf(o->path, sizeof o->path, "/dev/snd/pcmC%dD%dp", c, n);
        pthread_mutex_init(&o->lock, NULL);
        pthread_t t;
        if (!pthread_create(&t, NULL, play, o)) { pthread_detach(t); nouts++; }
    }
    closedir(d);
}

void sound_play(int i, float volume) {
    if (i < 0 || i >= nclips || !clips[i].s) return;
    for (int k = 0; k < nouts; k++) {
        Output *o = &outs[k];
        pthread_mutex_lock(&o->lock);
        o->v[o->next] = (Voice){ &clips[i], 0, volume };
        o->next = (o->next + 1) % VOICES;
        pthread_mutex_unlock(&o->lock);
    }
}
