/*
 * X11 screen capture backend (Xlib + MIT-SHM + XRandR + XDamage + XFixes).
 *
 * Ported from tailremote-x11 by Constantin Kryachko (AGPL-3.0), see tr_x11.h.
 * The virtual display (RandR monitor on an enlarged screen) is left out: this
 * backend streams the monitors that the X server already has, such as the
 * single screen of an Xvfb.
 *
 *  - displays come from XRandR monitors (id = monitor name, e.g. "screen");
 *  - frames are grabbed from the root window with XShmGetImage and handed on
 *    as XRGB8888 shm frames;
 *  - XDamage says when the monitor rectangle changed, so an idle screen costs
 *    almost nothing; after changes stop, a short train of "settle" frames
 *    lets the encoder refine static detail (as in the Hyprland backend);
 *  - the cursor is composited from XFixesGetCursorImage when enabled.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "x11/tr_x11.h"
#include "x11/tr_x11_internal.h"

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>
#include <unistd.h>

#define TR_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define TR_DRM_FORMAT_XRGB8888 TR_FOURCC('X', 'R', '2', '4')

#define TR_SETTLE_STEPS 6
static const int k_settle_intervals_ms[TR_SETTLE_STEPS] = {35, 50, 70, 95, 120, 150};
/* Re-send a frame at least this often even if nothing changed. */
#define TR_IDLE_REFRESH_US 1000000LL

typedef struct {
    char display_id[64];
    int target_fps;
    tr_frame_cb on_frame;
    void *userdata;

    pthread_t thread;
    bool thread_started;
    atomic_bool stop_req;
    atomic_bool settle_req;
    atomic_bool show_cursor;
} x11_capture_t;

static int64_t mono_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)ts.tv_nsec / 1000LL;
}

static void sleep_us(int64_t us) {
    if (us <= 0) return;
    struct timespec ts = {(time_t)(us / 1000000LL), (long)((us % 1000000LL) * 1000LL)};
    nanosleep(&ts, NULL);
}

/* ---------- connection ---------- */

static int x_io_error(Display *dpy) {
    (void)dpy;
    /* The X server went away (Xvfb restarted). Nothing here can recover the
     * connection, so exit and let the service manager start us again on the
     * new display. */
    fprintf(stderr, "[x11] lost the connection to the X server; exiting\n");
    _exit(75);
    return 0;
}

static pthread_once_t g_x11_once = PTHREAD_ONCE_INIT;
static void x11_init_once(void) {
    XInitThreads();
    XSetIOErrorHandler(x_io_error);
}

Display *tr_x11_open(void) {
    pthread_once(&g_x11_once, x11_init_once);
    return XOpenDisplay(NULL);
}

/* ---------- display enumeration ---------- */

static int crtc_refresh_hz(Display *dpy, XRRScreenResources *res, RRCrtc crtc_id) {
    if (!res || !crtc_id) return 60;
    XRRCrtcInfo *ci = XRRGetCrtcInfo(dpy, res, crtc_id);
    if (!ci) return 60;
    int hz = 60;
    for (int i = 0; i < res->nmode; i++) {
        const XRRModeInfo *m = &res->modes[i];
        if (m->id == ci->mode && m->hTotal && m->vTotal) {
            double r = (double)m->dotClock / ((double)m->hTotal * (double)m->vTotal);
            if (r > 1.0) hz = (int)(r + 0.5);
            break;
        }
    }
    XRRFreeCrtcInfo(ci);
    return hz;
}

int tr_x11_list_displays_dpy(Display *dpy, tr_display_t *out, int max_out) {
    if (!dpy || !out || max_out <= 0) return -1;
    Window root = DefaultRootWindow(dpy);
    int count = 0;
    int nmon = 0;
    int ev = 0, err = 0;
    bool randr = XRRQueryExtension(dpy, &ev, &err) ? true : false;
    XRRMonitorInfo *mons = randr ? XRRGetMonitors(dpy, root, True, &nmon) : NULL;
    XRRScreenResources *res = randr ? XRRGetScreenResourcesCurrent(dpy, root) : NULL;
    if (mons && nmon > 0) {
        for (int i = 0; i < nmon && count < max_out; i++) {
            tr_display_t *d = &out[count];
            memset(d, 0, sizeof(*d));
            char *name = XGetAtomName(dpy, mons[i].name);
            snprintf(d->id, sizeof(d->id), "%s", name ? name : "X11");
            snprintf(d->name, sizeof(d->name), "%s", name ? name : "X11");
            if (name) XFree(name);
            d->x = mons[i].x;
            d->y = mons[i].y;
            d->width = mons[i].width;
            d->height = mons[i].height;
            d->scale = 1.0f;
            d->primary = mons[i].primary ? true : false;
            d->refresh_hz = 60;
            if (res && mons[i].noutput > 0) {
                XRROutputInfo *oi = XRRGetOutputInfo(dpy, res, mons[i].outputs[0]);
                if (oi) {
                    d->refresh_hz = crtc_refresh_hz(dpy, res, oi->crtc);
                    XRRFreeOutputInfo(oi);
                }
            }
            count++;
        }
    }
    if (res) XRRFreeScreenResources(res);
    if (mons) XRRFreeMonitors(mons);
    if (count == 0) {
        /* No RandR monitors: expose the whole root window. */
        tr_display_t *d = &out[0];
        memset(d, 0, sizeof(*d));
        snprintf(d->id, sizeof(d->id), "screen");
        snprintf(d->name, sizeof(d->name), "X11 Screen");
        d->width = DisplayWidth(dpy, DefaultScreen(dpy));
        d->height = DisplayHeight(dpy, DefaultScreen(dpy));
        d->refresh_hz = 60;
        d->scale = 1.0f;
        d->primary = true;
        count = 1;
    }
    bool any_primary = false;
    for (int i = 0; i < count; i++) any_primary |= out[i].primary;
    if (!any_primary) out[0].primary = true;
    return count;
}

bool tr_x11_resolve_display(Display *dpy, const char *display_id, tr_display_t *out) {
    tr_display_t list[16];
    int n = tr_x11_list_displays_dpy(dpy, list, 16);
    if (n <= 0) return false;
    int pick = -1;
    if (display_id && display_id[0]) {
        for (int i = 0; i < n; i++) {
            if (strcmp(list[i].id, display_id) == 0) { pick = i; break; }
        }
    }
    if (pick < 0) {
        for (int i = 0; i < n; i++) {
            if (list[i].primary) { pick = i; break; }
        }
    }
    if (pick < 0) pick = 0;
    *out = list[pick];
    return true;
}

static int xdisp_list(tr_display_t *out, int max_out) {
    Display *dpy = tr_x11_open();
    if (!dpy) return -1;
    int n = tr_x11_list_displays_dpy(dpy, out, max_out);
    XCloseDisplay(dpy);
    return n;
}

static int xdisp_ensure_headless(int w, int h, int fps, float scale, char *out_name, size_t cap) {
    (void)w; (void)h; (void)fps; (void)scale;
    if (out_name && cap) out_name[0] = '\0';
    return -1; /* virtual displays are not supported on X11 here */
}

static int xdisp_remove_headless(const char *name) {
    (void)name;
    return -1;
}

static void xdisp_wake_dpms(void) {
    Display *dpy = tr_x11_open();
    if (!dpy) return;
    XResetScreenSaver(dpy);
    XFlush(dpy);
    XCloseDisplay(dpy);
}

/* ---------- cursor compositing ---------- */

static void blend_cursor(Display *dpy, uint8_t *pixels, uint32_t stride,
                         int mon_x, int mon_y, int w, int h) {
    XFixesCursorImage *ci = XFixesGetCursorImage(dpy);
    if (!ci) return;
    int cx = ci->x - ci->xhot - mon_x;
    int cy = ci->y - ci->yhot - mon_y;
    for (int y = 0; y < ci->height; y++) {
        int py = cy + y;
        if (py < 0 || py >= h) continue;
        uint32_t *row = (uint32_t *)(pixels + (size_t)py * stride);
        for (int x = 0; x < ci->width; x++) {
            int px = cx + x;
            if (px < 0 || px >= w) continue;
            /* XFixes pixels are premultiplied ARGB stored in unsigned long. */
            uint32_t s = (uint32_t)ci->pixels[(size_t)y * ci->width + x];
            uint32_t a = s >> 24;
            if (a == 0) continue;
            if (a == 255) { row[px] = s; continue; }
            uint32_t d = row[px];
            uint32_t inv = 255u - a;
            uint32_t r = ((s >> 16) & 0xff) + (((d >> 16) & 0xff) * inv) / 255u;
            uint32_t g = ((s >> 8) & 0xff) + (((d >> 8) & 0xff) * inv) / 255u;
            uint32_t b = (s & 0xff) + ((d & 0xff) * inv) / 255u;
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            row[px] = 0xff000000u | (r << 16) | (g << 8) | b;
        }
    }
    XFree(ci);
}

/* ---------- capture thread ---------- */

typedef struct {
    Display *dpy;
    Window root;
    XImage *img;
    XShmSegmentInfo shm;
    bool shm_attached;
    uint8_t *frame;      /* copy handed to the encoder (cursor composited here) */
    size_t frame_size;
    int damage_event_base;
    Damage damage;
    bool have_damage;
    bool have_xfixes;
    tr_display_t disp;
} x11cap_t;

static void x11cap_release_image(x11cap_t *x) {
    if (x->shm_attached) {
        XShmDetach(x->dpy, &x->shm);
        XSync(x->dpy, False);
        x->shm_attached = false;
    }
    if (x->img) {
        x->img->data = NULL;
        XDestroyImage(x->img);
        x->img = NULL;
    }
    if (x->shm.shmaddr && x->shm.shmaddr != (char *)-1) {
        shmdt(x->shm.shmaddr);
    }
    x->shm.shmaddr = NULL;
    x->shm.shmid = -1;
}

static bool x11cap_alloc_image(x11cap_t *x) {
    x11cap_release_image(x);
    int scr = DefaultScreen(x->dpy);
    x->img = XShmCreateImage(x->dpy, DefaultVisual(x->dpy, scr), (unsigned)DefaultDepth(x->dpy, scr),
                             ZPixmap, NULL, &x->shm, (unsigned)x->disp.width, (unsigned)x->disp.height);
    if (!x->img) return false;
    if (x->img->bits_per_pixel != 32) {
        fprintf(stderr, "[x11-capture] unsupported %d bpp root visual (need 32)\n", x->img->bits_per_pixel);
        XDestroyImage(x->img);
        x->img = NULL;
        return false;
    }
    x->shm.shmid = shmget(IPC_PRIVATE, (size_t)x->img->bytes_per_line * (size_t)x->img->height,
                          IPC_CREAT | 0600);
    if (x->shm.shmid < 0) { x11cap_release_image(x); return false; }
    x->shm.shmaddr = x->img->data = (char *)shmat(x->shm.shmid, NULL, 0);
    if (x->shm.shmaddr == (char *)-1) {
        shmctl(x->shm.shmid, IPC_RMID, NULL);
        x->img->data = NULL;
        x11cap_release_image(x);
        return false;
    }
    x->shm.readOnly = False;
    if (!XShmAttach(x->dpy, &x->shm)) {
        shmctl(x->shm.shmid, IPC_RMID, NULL);
        x11cap_release_image(x);
        return false;
    }
    XSync(x->dpy, False);
    /* Mark for deletion once the server has attached: freed when both sides detach. */
    shmctl(x->shm.shmid, IPC_RMID, NULL);
    x->shm_attached = true;

    size_t need = (size_t)x->img->bytes_per_line * (size_t)x->img->height;
    if (x->frame_size < need) {
        uint8_t *nb = (uint8_t *)realloc(x->frame, need);
        if (!nb) return false;
        x->frame = nb;
        x->frame_size = need;
    }
    return true;
}

static bool x11cap_open(x11cap_t *x, const char *display_id) {
    memset(x, 0, sizeof(*x));
    x->shm.shmid = -1;
    x->dpy = tr_x11_open();
    if (!x->dpy) {
        fprintf(stderr, "[x11-capture] cannot open X display (DISPLAY=%s)\n",
                getenv("DISPLAY") ? getenv("DISPLAY") : "unset");
        return false;
    }
    if (!XShmQueryExtension(x->dpy)) {
        fprintf(stderr, "[x11-capture] MIT-SHM extension not available\n");
        return false;
    }
    x->root = DefaultRootWindow(x->dpy);
    if (!tr_x11_resolve_display(x->dpy, display_id, &x->disp)) return false;

    int ev = 0, err = 0;
    if (getenv("TAILREMOTE_X11_NO_DAMAGE") == NULL && XDamageQueryExtension(x->dpy, &ev, &err)) {
        x->damage_event_base = ev;
        x->damage = XDamageCreate(x->dpy, x->root, XDamageReportNonEmpty);
        x->have_damage = x->damage != 0;
    }
    x->have_xfixes = XFixesQueryExtension(x->dpy, &ev, &err) ? true : false;
    return x11cap_alloc_image(x);
}

static void x11cap_close(x11cap_t *x) {
    if (x->dpy) {
        x11cap_release_image(x);
        if (x->have_damage) XDamageDestroy(x->dpy, x->damage);
        XCloseDisplay(x->dpy);
    }
    free(x->frame);
    memset(x, 0, sizeof(*x));
}

/* Drain damage events; returns true if the monitor rectangle was touched. */
static bool x11cap_poll_damage(x11cap_t *x) {
    if (!x->have_damage) return true;
    bool dirty = false;
    bool any = false;
    while (XPending(x->dpy) > 0) {
        XEvent e;
        XNextEvent(x->dpy, &e);
        if (e.type == x->damage_event_base + XDamageNotify) {
            any = true;
            const XDamageNotifyEvent *de = (const XDamageNotifyEvent *)&e;
            const XRectangle *a = &de->area;
            if (a->x < x->disp.x + x->disp.width && a->x + a->width > x->disp.x &&
                a->y < x->disp.y + x->disp.height && a->y + a->height > x->disp.y) {
                dirty = true;
            }
        }
    }
    if (any) XDamageSubtract(x->dpy, x->damage, None, None);
    return dirty;
}

static void emit(x11_capture_t *cap, x11cap_t *x, bool is_settle) {
    tr_frame_t f;
    memset(&f, 0, sizeof(f));
    f.width = (uint32_t)x->img->width;
    f.height = (uint32_t)x->img->height;
    f.stride = (uint32_t)x->img->bytes_per_line;
    f.drm_format = TR_DRM_FORMAT_XRGB8888;
    f.dmabuf_fd = -1;
    f.shm_data = x->frame;
    f.shm_size = (size_t)f.stride * f.height;
    f.pts_us = mono_us();
    f.is_dmabuf = false;
    f.is_settle = is_settle;
    cap->on_frame(&f, cap->userdata);
}

static void *capture_thread_main(void *arg) {
    x11_capture_t *cap = (x11_capture_t *)arg;
    x11cap_t x;
    if (!x11cap_open(&x, cap->display_id)) {
        x11cap_close(&x);
        return NULL;
    }
    fprintf(stderr, "[x11-capture] capturing %s %dx%d+%d+%d @%dfps (damage=%s)\n",
            x.disp.id, x.disp.width, x.disp.height, x.disp.x, x.disp.y,
            cap->target_fps, x.have_damage ? "yes" : "no");

    const int fps = cap->target_fps > 0 ? cap->target_fps : 60;
    const int64_t interval = 1000000LL / fps;
    int64_t next_tick = mono_us();
    int64_t last_emit = 0;
    int64_t last_geom_check = mono_us();
    int settle_remaining = 0;
    bool have_frame = false;
    int last_cx = -1, last_cy = -1;

    while (!atomic_load(&cap->stop_req)) {
        int64_t now = mono_us();
        if (next_tick > now) {
            sleep_us(next_tick - now);
            now = mono_us();
        }
        next_tick += interval;
        if (next_tick < now - interval) next_tick = now + interval; /* fell behind: resync */

        /* Re-read monitor geometry every 2 s (xrandr changes, resolution switch). */
        if (now - last_geom_check > 2000000LL) {
            last_geom_check = now;
            tr_display_t nd;
            if (tr_x11_resolve_display(x.dpy, cap->display_id, &nd) &&
                (nd.width != x.disp.width || nd.height != x.disp.height ||
                 nd.x != x.disp.x || nd.y != x.disp.y)) {
                x.disp = nd;
                if (!x11cap_alloc_image(&x)) break;
                have_frame = false;
            }
        }

        bool dirty = x11cap_poll_damage(&x);
        bool show_cursor = atomic_load(&cap->show_cursor);
        if (show_cursor && x.have_xfixes) {
            Window rr, cr; int rx, ry, wx, wy; unsigned int mask;
            if (XQueryPointer(x.dpy, x.root, &rr, &cr, &rx, &ry, &wx, &wy, &mask)) {
                if (rx != last_cx || ry != last_cy) {
                    last_cx = rx; last_cy = ry;
                    dirty = true;
                }
            }
        }
        if (atomic_exchange(&cap->settle_req, false)) dirty = true;
        if (!have_frame || now - last_emit > TR_IDLE_REFRESH_US) dirty = true;

        if (dirty) {
            if (!XShmGetImage(x.dpy, x.root, x.img, x.disp.x, x.disp.y, AllPlanes)) {
                sleep_us(50000);
                continue;
            }
            size_t sz = (size_t)x.img->bytes_per_line * (size_t)x.img->height;
            memcpy(x.frame, x.img->data, sz);
            if (show_cursor && x.have_xfixes) {
                blend_cursor(x.dpy, x.frame, (uint32_t)x.img->bytes_per_line,
                             x.disp.x, x.disp.y, x.img->width, x.img->height);
            }
            emit(cap, &x, false);
            have_frame = true;
            last_emit = mono_us();
            settle_remaining = TR_SETTLE_STEPS;
            continue;
        }

        if (settle_remaining > 0 && have_frame) {
            int idx = TR_SETTLE_STEPS - settle_remaining;
            if (now >= last_emit + (int64_t)k_settle_intervals_ms[idx] * 1000LL) {
                emit(cap, &x, true);
                last_emit = mono_us();
                settle_remaining--;
            }
        }
    }
    x11cap_close(&x);
    return NULL;
}

/* ---------- alt ops ---------- */

static void *xcap_create(const char *display_id, int target_fps, tr_frame_cb on_frame, void *userdata) {
    if (!on_frame) return NULL;
    x11_capture_t *cap = (x11_capture_t *)calloc(1, sizeof(*cap));
    if (!cap) return NULL;
    snprintf(cap->display_id, sizeof(cap->display_id), "%s", display_id ? display_id : "");
    cap->target_fps = target_fps > 0 ? target_fps : 60;
    if (cap->target_fps > 240) cap->target_fps = 240;
    cap->on_frame = on_frame;
    cap->userdata = userdata;
    atomic_init(&cap->stop_req, false);
    atomic_init(&cap->settle_req, false);
    atomic_init(&cap->show_cursor, true);
    return cap;
}

static int xcap_start(void *impl) {
    x11_capture_t *cap = (x11_capture_t *)impl;
    if (!cap) return -1;
    if (cap->thread_started) return 0;
    /* Fail fast (and synchronously) if X is not reachable. */
    Display *probe = tr_x11_open();
    if (!probe) return -1;
    XCloseDisplay(probe);
    atomic_store(&cap->stop_req, false);
    if (pthread_create(&cap->thread, NULL, capture_thread_main, cap) != 0) return -1;
    cap->thread_started = true;
    return 0;
}

static void xcap_stop(void *impl) {
    x11_capture_t *cap = (x11_capture_t *)impl;
    if (!cap || !cap->thread_started) return;
    atomic_store(&cap->stop_req, true);
    pthread_join(cap->thread, NULL);
    cap->thread_started = false;
}

static void xcap_set_show_cursor(void *impl, bool show) {
    x11_capture_t *cap = (x11_capture_t *)impl;
    if (cap) atomic_store(&cap->show_cursor, show);
}

static void xcap_request_settle(void *impl) {
    x11_capture_t *cap = (x11_capture_t *)impl;
    if (cap) atomic_store(&cap->settle_req, true);
}

static void xcap_destroy(void *impl) {
    if (!impl) return;
    xcap_stop(impl);
    free(impl);
}

static const tr_capture_alt_ops_t k_x11_capture = {
    .name = "x11",
    .create = xcap_create,
    .start = xcap_start,
    .stop = xcap_stop,
    .set_show_cursor = xcap_set_show_cursor,
    .request_settle = xcap_request_settle,
    .destroy = xcap_destroy,
};

static const tr_display_alt_ops_t k_x11_display = {
    .list_displays = xdisp_list,
    .ensure_headless = xdisp_ensure_headless,
    .remove_headless = xdisp_remove_headless,
    .wake_dpms = xdisp_wake_dpms,
};

const tr_capture_alt_ops_t *tr_capture_x11_ops(void) { return &k_x11_capture; }
const tr_display_alt_ops_t *tr_display_x11_ops(void) { return &k_x11_display; }
