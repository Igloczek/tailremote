/*
 * X11 input injection backend (XTest).
 *
 * Ported from tailremote-x11 by Constantin Kryachko (AGPL-3.0), see tr_x11.h.
 *
 * Mouse coordinates arrive normalized to the streamed display and are mapped
 * onto that XRandR monitor's rectangle in root-window space. Keys arrive as
 * DOM KeyboardEvent.code values and are injected as physical keys
 * (evdev + 8 = X keycode, which is what Xorg's evdev/libinput drivers and
 * Xvfb's default "evdev" XKB rules use), so the host's own layout applies.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "x11/tr_x11.h"
#include "x11/tr_x11_internal.h"

#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    pthread_mutex_t lock;
    Display *dpy;
    bool xtest_ok;
    char display_id[64];
    tr_display_t disp;
    int64_t disp_checked_us;
    uint64_t held_keys[4];   /* X keycodes 0..255 */
    uint32_t held_buttons;   /* bit per X button 1..9 */
    double wheel_acc_x;
    double wheel_acc_y;
} x11_input_t;

static int64_t mono_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)ts.tv_nsec / 1000LL;
}

static bool bit_get(const uint64_t bits[4], unsigned k) {
    return k < 256 && (bits[k >> 6] & (1ULL << (k & 63u))) != 0;
}

static void bit_set(uint64_t bits[4], unsigned k, bool on) {
    if (k >= 256) return;
    if (on) bits[k >> 6] |= 1ULL << (k & 63u);
    else bits[k >> 6] &= ~(1ULL << (k & 63u));
}

/* Refresh the target monitor geometry at most every 2 s (handles xrandr changes). */
static void refresh_display_locked(x11_input_t *in, bool force) {
    int64_t now = mono_us();
    if (!force && now - in->disp_checked_us < 2000000LL) return;
    in->disp_checked_us = now;
    tr_display_t d;
    if (tr_x11_resolve_display(in->dpy, in->display_id, &d)) in->disp = d;
}

static double wheel_step_px(void) {
    static double step = 0.0;
    if (step <= 0.0) {
        const char *e = getenv("TAILREMOTE_X11_WHEEL_STEP");
        double v = e ? atof(e) : 0.0;
        step = (v >= 1.0 && v <= 1000.0) ? v : 60.0;
    }
    return step;
}

static void *xin_create(const char *display_id) {
    x11_input_t *in = (x11_input_t *)calloc(1, sizeof(*in));
    if (!in) return NULL;
    pthread_mutex_init(&in->lock, NULL);
    snprintf(in->display_id, sizeof(in->display_id), "%s", display_id ? display_id : "");
    in->dpy = tr_x11_open();
    if (!in->dpy) {
        fprintf(stderr, "[x11-input] cannot open X display; input disabled\n");
        return in; /* keep a valid object so callers don't crash */
    }
    int ev, err, maj, min;
    in->xtest_ok = XTestQueryExtension(in->dpy, &ev, &err, &maj, &min) ? true : false;
    if (!in->xtest_ok) fprintf(stderr, "[x11-input] XTEST extension missing; input disabled\n");
    refresh_display_locked(in, true);
    return in;
}

static void xin_set_output(void *impl, const char *display_id) {
    x11_input_t *in = (x11_input_t *)impl;
    if (!in) return;
    pthread_mutex_lock(&in->lock);
    snprintf(in->display_id, sizeof(in->display_id), "%s", display_id ? display_id : "");
    if (in->dpy) refresh_display_locked(in, true);
    pthread_mutex_unlock(&in->lock);
}

static void release_all_locked(x11_input_t *in) {
    if (!in->dpy || !in->xtest_ok) return;
    for (unsigned k = 0; k < 256; k++) {
        if (bit_get(in->held_keys, k)) XTestFakeKeyEvent(in->dpy, k, False, CurrentTime);
    }
    memset(in->held_keys, 0, sizeof(in->held_keys));
    for (unsigned b = 1; b < 10; b++) {
        if (in->held_buttons & (1u << b)) XTestFakeButtonEvent(in->dpy, b, False, CurrentTime);
    }
    in->held_buttons = 0;
    XFlush(in->dpy);
}

static void xin_destroy(void *impl) {
    x11_input_t *in = (x11_input_t *)impl;
    if (!in) return;
    pthread_mutex_lock(&in->lock);
    release_all_locked(in);
    if (in->dpy) XCloseDisplay(in->dpy);
    in->dpy = NULL;
    pthread_mutex_unlock(&in->lock);
    pthread_mutex_destroy(&in->lock);
    free(in);
}

static void xin_mouse_move(void *impl, double norm_x, double norm_y) {
    x11_input_t *in = (x11_input_t *)impl;
    if (!in || !isfinite(norm_x) || !isfinite(norm_y)) return;
    if (norm_x < 0.0) norm_x = 0.0;
    if (norm_x > 1.0) norm_x = 1.0;
    if (norm_y < 0.0) norm_y = 0.0;
    if (norm_y > 1.0) norm_y = 1.0;
    pthread_mutex_lock(&in->lock);
    if (in->dpy && in->xtest_ok) {
        refresh_display_locked(in, false);
        int w = in->disp.width > 0 ? in->disp.width : 1;
        int h = in->disp.height > 0 ? in->disp.height : 1;
        int x = in->disp.x + (int)lround(norm_x * (double)(w - 1));
        int y = in->disp.y + (int)lround(norm_y * (double)(h - 1));
        /* screen -1 = current screen of the pointer; coordinates are root-relative. */
        XTestFakeMotionEvent(in->dpy, -1, x, y, CurrentTime);
        XFlush(in->dpy);
    }
    pthread_mutex_unlock(&in->lock);
}

static unsigned dom_button_to_x(uint32_t idx) {
    switch (idx) {
    case 0: return 1; /* left */
    case 1: return 2; /* middle */
    case 2: return 3; /* right */
    case 3: return 8; /* back */
    case 4: return 9; /* forward */
    default: return 0;
    }
}

static void xin_mouse_button(void *impl, uint32_t button_index, bool down) {
    x11_input_t *in = (x11_input_t *)impl;
    if (!in) return;
    unsigned b = dom_button_to_x(button_index);
    if (!b) return;
    pthread_mutex_lock(&in->lock);
    if (in->dpy && in->xtest_ok) {
        bool held = (in->held_buttons & (1u << b)) != 0;
        if (down != held) {
            XTestFakeButtonEvent(in->dpy, b, down ? True : False, CurrentTime);
            if (down) in->held_buttons |= 1u << b;
            else in->held_buttons &= ~(1u << b);
            XFlush(in->dpy);
        }
    }
    pthread_mutex_unlock(&in->lock);
}

static void click_button_locked(x11_input_t *in, unsigned b, int count) {
    for (int i = 0; i < count; i++) {
        XTestFakeButtonEvent(in->dpy, b, True, CurrentTime);
        XTestFakeButtonEvent(in->dpy, b, False, CurrentTime);
    }
}

static void xin_mouse_wheel(void *impl, double dx, double dy) {
    x11_input_t *in = (x11_input_t *)impl;
    if (!in) return;
    if (!isfinite(dx)) dx = 0.0;
    if (!isfinite(dy)) dy = 0.0;
    if (dx == 0.0 && dy == 0.0) return;
    if (dx < -10000.0) dx = -10000.0;
    if (dx > 10000.0) dx = 10000.0;
    if (dy < -10000.0) dy = -10000.0;
    if (dy > 10000.0) dy = 10000.0;
    const double step = wheel_step_px();
    pthread_mutex_lock(&in->lock);
    if (in->dpy && in->xtest_ok) {
        /* Reset the accumulator when the direction flips so reversals feel immediate. */
        if ((dy > 0) != (in->wheel_acc_y > 0) && in->wheel_acc_y != 0.0) in->wheel_acc_y = 0.0;
        if ((dx > 0) != (in->wheel_acc_x > 0) && in->wheel_acc_x != 0.0) in->wheel_acc_x = 0.0;
        in->wheel_acc_y += dy;
        in->wheel_acc_x += dx;
        int ny = (int)(in->wheel_acc_y / step);
        int nx = (int)(in->wheel_acc_x / step);
        /* A big single delta below one step from a mouse notch should not be lost. */
        if (ny == 0 && fabs(dy) >= step * 0.5 && fabs(in->wheel_acc_y) >= step * 0.5)
            ny = dy > 0 ? 1 : -1;
        if (nx == 0 && fabs(dx) >= step * 0.5 && fabs(in->wheel_acc_x) >= step * 0.5)
            nx = dx > 0 ? 1 : -1;
        in->wheel_acc_y -= ny * step;
        in->wheel_acc_x -= nx * step;
        if (ny > 20) ny = 20;
        if (ny < -20) ny = -20;
        if (nx > 20) nx = 20;
        if (nx < -20) nx = -20;
        /* DOM deltaY > 0 = scroll down = X button 5. */
        if (ny > 0) click_button_locked(in, 5, ny);
        if (ny < 0) click_button_locked(in, 4, -ny);
        if (nx > 0) click_button_locked(in, 7, nx);
        if (nx < 0) click_button_locked(in, 6, -nx);
        if (nx || ny) XFlush(in->dpy);
    }
    pthread_mutex_unlock(&in->lock);
}

static void xin_key(void *impl, const char *dom_code, bool down, uint8_t mods) {
    (void)mods; /* modifiers arrive as their own key events */
    x11_input_t *in = (x11_input_t *)impl;
    if (!in) return;
    uint32_t ev = tr_input_dom_code_to_evdev(dom_code);
    if (ev == 0 || ev + 8 > 255) return;
    unsigned kc = ev + 8;
    pthread_mutex_lock(&in->lock);
    if (in->dpy && in->xtest_ok) {
        bool held = bit_get(in->held_keys, kc);
        if (down && held) {
            /* Browser auto-repeat: X autorepeats held XTest keys itself. */
        } else if (!down && !held) {
            /* Stray release (e.g. after release_all). */
        } else {
            XTestFakeKeyEvent(in->dpy, kc, down ? True : False, CurrentTime);
            bit_set(in->held_keys, kc, down);
            XFlush(in->dpy);
        }
    }
    pthread_mutex_unlock(&in->lock);
}

static void xin_release_all(void *impl) {
    x11_input_t *in = (x11_input_t *)impl;
    if (!in) return;
    pthread_mutex_lock(&in->lock);
    release_all_locked(in);
    pthread_mutex_unlock(&in->lock);
}

static const tr_input_alt_ops_t k_x11_input = {
    .name = "x11",
    .create = xin_create,
    .set_output = xin_set_output,
    .mouse_move = xin_mouse_move,
    .mouse_button = xin_mouse_button,
    .mouse_wheel = xin_mouse_wheel,
    .key = xin_key,
    .release_all = xin_release_all,
    .destroy = xin_destroy,
};

const tr_input_alt_ops_t *tr_input_x11_ops(void) { return &k_x11_input; }
