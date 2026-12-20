/* Draws straight to the TV through the kernel (DRM/KMS) with plain memory buffers,
   so no desktop, GPU driver or graphics library is needed. */
#include "launcher.h"
#include <drm/drm.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static int fd = -1, front, flips_ok;
static uint32_t conn_id, crtc_id;
static struct drm_mode_modeinfo mode;
static struct { uint32_t handle, fb, pitch; uint64_t size; uint8_t *map; } buf[2];
static Image canvas;

static int io(unsigned long req, void *arg) {
    int r;
    do r = ioctl(fd, req, arg); while (r < 0 && (errno == EINTR || errno == EAGAIN));
    return r;
}

/* probe = ask the TV again (slow); otherwise use what the kernel already knows */
static bool get_connector(uint32_t id, bool probe, struct drm_mode_get_connector *c,
                          struct drm_mode_modeinfo **modes, uint32_t **encs) {
    struct drm_mode_modeinfo dummy;
    memset(c, 0, sizeof *c);
    c->connector_id = id;
    if (!probe) { c->count_modes = 1; c->modes_ptr = (uintptr_t)&dummy; }
    if (io(DRM_IOCTL_MODE_GETCONNECTOR, c)) return false;
    if (!modes) return true;
    *modes = calloc(c->count_modes + 1, sizeof **modes);
    *encs = calloc(c->count_encoders + 1, sizeof **encs);
    c->modes_ptr = (uintptr_t)*modes; c->encoders_ptr = (uintptr_t)*encs;
    c->count_props = 0;
    if (io(DRM_IOCTL_MODE_GETCONNECTOR, c)) { free(*modes); free(*encs); return false; }
    return true;
}

static bool make_buffer(int i) {
    struct drm_mode_create_dumb cr = { .width = mode.hdisplay, .height = mode.vdisplay, .bpp = 32 };
    if (io(DRM_IOCTL_MODE_CREATE_DUMB, &cr)) return false;
    struct drm_mode_fb_cmd fb = { .width = cr.width, .height = cr.height, .pitch = cr.pitch, .bpp = 32, .depth = 24, .handle = cr.handle };
    struct drm_mode_map_dumb mp = { .handle = cr.handle };
    if (io(DRM_IOCTL_MODE_ADDFB, &fb) || io(DRM_IOCTL_MODE_MAP_DUMB, &mp)) return false;
    void *m = mmap(NULL, cr.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mp.offset);
    if (m == MAP_FAILED) return false;
    buf[i].handle = cr.handle; buf[i].fb = fb.fb_id; buf[i].pitch = cr.pitch; buf[i].size = cr.size; buf[i].map = m;
    memset(m, 0, cr.size);
    return true;
}

static bool set_crtc(uint32_t fb) {
    struct drm_mode_crtc c = { .crtc_id = crtc_id, .fb_id = fb, .set_connectors_ptr = (uintptr_t)&conn_id,
                               .count_connectors = 1, .mode = mode, .mode_valid = 1 };
    return io(DRM_IOCTL_MODE_SETCRTC, &c) == 0;
}

static bool try_connector(uint32_t id, const uint32_t *crtcs, int ncrtcs) {
    struct drm_mode_get_connector c;
    struct drm_mode_modeinfo *modes;
    uint32_t *encs;
    if (!get_connector(id, true, &c, &modes, &encs)) return false;
    bool ok = false;
    if (c.connection == 1 && c.count_modes) {
        /* The TV's preferred mode, except that 4K is drawn at 1080p60 when the TV offers it */
        int best = 0;
        for (int i = (int)c.count_modes - 1; i >= 0; i--)
            if (modes[i].type & DRM_MODE_TYPE_PREFERRED) best = i;
        if (modes[best].vdisplay > 1080)
            for (int i = (int)c.count_modes - 1; i >= 0; i--)
                if (modes[i].hdisplay == 1920 && modes[i].vdisplay == 1080 && modes[i].vrefresh == 60 &&
                    !(modes[i].flags & DRM_MODE_FLAG_INTERLACE)) best = i;
        mode = modes[best];
        conn_id = id;
        if (make_buffer(0) && make_buffer(1)) {
            for (uint32_t e = 0; e < c.count_encoders && !ok; e++) {
                struct drm_mode_get_encoder en = { .encoder_id = encs[e] };
                if (io(DRM_IOCTL_MODE_GETENCODER, &en)) continue;
                for (int k = 0; k < ncrtcs && !ok; k++)
                    if (en.possible_crtcs >> k & 1) { crtc_id = crtcs[k]; ok = set_crtc(buf[0].fb); }
            }
        }
        if (!ok) fprintf(stderr, "could not use the display: %s\n", strerror(errno));
    }
    free(modes); free(encs);
    return ok;
}

bool display_open(void) {
    for (int n = 0; n < 8; n++) {                    /* the Pi also has a "card" for its AI chip */
        char p[32];
        snprintf(p, sizeof p, "/dev/dri/card%d", n);
        fd = open(p, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        uint32_t crtcs[16], conns[32];
        struct drm_mode_card_res r = {0};
        if (!io(DRM_IOCTL_MODE_GETRESOURCES, &r) && r.count_crtcs && r.count_connectors && r.count_crtcs <= 16 && r.count_connectors <= 32) {
            struct drm_mode_card_res q = { .crtc_id_ptr = (uintptr_t)crtcs, .connector_id_ptr = (uintptr_t)conns,
                                           .count_crtcs = r.count_crtcs, .count_connectors = r.count_connectors };
            if (!io(DRM_IOCTL_MODE_GETRESOURCES, &q))
                for (uint32_t i = 0; i < q.count_connectors && i < 32; i++)
                    if (try_connector(conns[i], crtcs, q.count_crtcs)) {
                        canvas.w = mode.hdisplay; canvas.h = mode.vdisplay;
                        canvas.px = calloc((size_t)canvas.w * canvas.h, 4);
                        front = 0; flips_ok = 1;
                        return true;
                    }
        }
        display_close();
    }
    return false;
}

void display_close(void) {
    for (int i = 0; i < 2; i++) if (buf[i].map) munmap(buf[i].map, buf[i].size);
    memset(buf, 0, sizeof buf);
    free(canvas.px);
    memset(&canvas, 0, sizeof canvas);
    if (fd >= 0) close(fd);                          /* also releases the screen for the next program */
    fd = -1;
}

bool display_is_open(void) { return fd >= 0; }
Image *display_canvas(void) { return &canvas; }

bool display_check(void) {
    struct drm_mode_get_connector c;
    return get_connector(conn_id, false, &c, NULL, NULL) && c.connection != 2;
}

void display_present(void) {
    int b = !front;
    for (int y = 0; y < canvas.h; y++)
        memcpy(buf[b].map + (size_t)y * buf[b].pitch, canvas.px + (size_t)y * canvas.w, (size_t)canvas.w * 4);
    if (flips_ok) {
        struct drm_mode_crtc_page_flip f = { .crtc_id = crtc_id, .fb_id = buf[b].fb, .flags = DRM_MODE_PAGE_FLIP_EVENT };
        if (!io(DRM_IOCTL_MODE_PAGE_FLIP, &f)) {
            struct pollfd p = { .fd = fd, .events = POLLIN };
            char ev[1024];
            if (poll(&p, 1, 200) > 0 && read(fd, ev, sizeof ev) < 0) perror("display event");
        } else {
            flips_ok = 0;
        }
    }
    if (!flips_ok) { set_crtc(buf[b].fb); usleep(16000); }
    front = b;
}
