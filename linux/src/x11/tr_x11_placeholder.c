/*
 * `tailremote x11-placeholder`: a full-screen notice on the X display in
 * DISPLAY, used by tailremote-x11-follow on its own Xvfb while the program
 * whose screen should be shared has not started its Xvfb yet. The text comes
 * from --title / --line arguments (UTF-8, drawn with Xft) or a built-in Polish
 * default. Runs until killed.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "x11/tr_x11.h"

#include <X11/Xft/Xft.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TR_PH_MAX_LINES 8

static const char *k_default_title = "Przeglądarka agentów jeszcze nie działa";
static const char *k_default_lines[] = {
    "Uruchomi się, gdy agent pierwszy raz użyje przeglądarki na tym komputerze",
    "(na przykład po restarcie maszyny).",
    "Potem ten ekran sam przełączy się na przeglądarkę.",
    NULL,
};

static void draw_centered(Display *dpy, XftDraw *draw, XftFont *font, XftColor *color,
                          int width, int y, const char *text) {
    XGlyphInfo ext;
    XftTextExtentsUtf8(dpy, font, (const FcChar8 *)text, (int)strlen(text), &ext);
    int x = (width - (int)ext.xOff) / 2;
    if (x < 16) x = 16;
    XftDrawStringUtf8(draw, color, font, x, y, (const FcChar8 *)text, (int)strlen(text));
}

int tr_x11_placeholder_main(int argc, char **argv) {
    const char *title = k_default_title;
    const char *lines[TR_PH_MAX_LINES + 1] = {0};
    int nlines = 0;
    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) {
            title = argv[++i];
        } else if (strcmp(argv[i], "--line") == 0 && i + 1 < argc && nlines < TR_PH_MAX_LINES) {
            lines[nlines++] = argv[++i];
        }
    }
    if (nlines == 0) {
        for (int i = 0; k_default_lines[i] && i < TR_PH_MAX_LINES; i++) lines[nlines++] = k_default_lines[i];
    }

    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) {
        fprintf(stderr, "x11-placeholder: cannot open DISPLAY=%s\n", getenv("DISPLAY") ? getenv("DISPLAY") : "");
        return 1;
    }
    int scr = DefaultScreen(dpy);
    Window root = RootWindow(dpy, scr);
    int width = DisplayWidth(dpy, scr), height = DisplayHeight(dpy, scr);
    Visual *visual = DefaultVisual(dpy, scr);
    Colormap cmap = DefaultColormap(dpy, scr);

    XSetWindowAttributes attrs;
    memset(&attrs, 0, sizeof(attrs));
    attrs.override_redirect = True;
    attrs.background_pixel = 0x1e1f24;
    attrs.event_mask = ExposureMask | StructureNotifyMask;
    Window win = XCreateWindow(dpy, root, 0, 0, (unsigned)width, (unsigned)height, 0, CopyFromParent,
                               InputOutput, CopyFromParent,
                               CWOverrideRedirect | CWBackPixel | CWEventMask, &attrs);
    XStoreName(dpy, win, "TailRemote");
    /* No pointer on the notice: an empty 1x1 cursor. */
    static char empty_bits[1] = {0};
    Pixmap blank = XCreateBitmapFromData(dpy, win, empty_bits, 1, 1);
    XColor black;
    memset(&black, 0, sizeof(black));
    Cursor none = XCreatePixmapCursor(dpy, blank, blank, &black, &black, 0, 0);
    XDefineCursor(dpy, win, none);
    XFreePixmap(dpy, blank);
    XMapRaised(dpy, win);

    int title_px = height / 24 > 20 ? height / 24 : 20;
    int body_px = height / 45 > 14 ? height / 45 : 14;
    char pattern[96];
    snprintf(pattern, sizeof(pattern), "sans:bold:pixelsize=%d", title_px);
    XftFont *title_font = XftFontOpenName(dpy, scr, pattern);
    snprintf(pattern, sizeof(pattern), "sans:pixelsize=%d", body_px);
    XftFont *body_font = XftFontOpenName(dpy, scr, pattern);
    if (!title_font || !body_font) {
        fprintf(stderr, "x11-placeholder: no usable font\n");
        return 1;
    }
    XftDraw *draw = XftDrawCreate(dpy, win, visual, cmap);
    XftColor fg, dim;
    XftColorAllocName(dpy, visual, cmap, "#f2f2f2", &fg);
    XftColorAllocName(dpy, visual, cmap, "#a9acb5", &dim);

    for (;;) {
        XEvent ev;
        XNextEvent(dpy, &ev);
        if (ev.type == ConfigureNotify) {
            width = ev.xconfigure.width;
            height = ev.xconfigure.height;
        }
        if (ev.type != Expose || ev.xexpose.count != 0) continue;
        XClearWindow(dpy, win);
        int gap = body_px * 2 / 3;
        int block = title_px + gap * 2 + nlines * (body_px + gap);
        int y = (height - block) / 2 + title_px;
        draw_centered(dpy, draw, title_font, &fg, width, y, title);
        y += gap * 2;
        for (int i = 0; i < nlines; i++) {
            y += body_px + gap;
            draw_centered(dpy, draw, body_font, &dim, width, y, lines[i]);
        }
        XFlush(dpy);
    }
    return 0;
}
