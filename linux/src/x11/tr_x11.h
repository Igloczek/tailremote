#pragma once

/*
 * X11 backend (built with -DTAILREMOTE_X11=ON).
 *
 * Ported from the X11 backend of github.com/algorithmspatterns/tailremote-x11
 * (Constantin Kryachko, AGPL-3.0, commit 27180c57 "Add X11 backend for the
 * Linux host"), reduced to what an existing X server needs: MIT-SHM capture
 * with XDamage and an XFixes cursor, XTest input, XRandR monitors and an
 * xclip clipboard. It plugs into the same alternate-backend ops as the KDE
 * portal, so the Wayland build and backends are unchanged.
 *
 * Selected at run time when TAILREMOTE_BACKEND=x11, or when DISPLAY is set
 * and WAYLAND_DISPLAY is not (for example on a headless Xvfb).
 */

#include "capture/tr_capture_alt.h"
#include "input/tr_input_alt.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool tr_x11_selected(void);

const tr_capture_alt_ops_t *tr_capture_x11_ops(void);
const tr_display_alt_ops_t *tr_display_x11_ops(void);
const tr_input_alt_ops_t *tr_input_x11_ops(void);

int tr_x11_clipboard_read(char *mime_out, size_t mime_cap, uint8_t **data_out, size_t *len_out);
int tr_x11_clipboard_write(const char *mime, const uint8_t *data, size_t len);

/* `tailremote x11-placeholder`: full-screen notice shown while the real screen is missing. */
int tr_x11_placeholder_main(int argc, char **argv);
