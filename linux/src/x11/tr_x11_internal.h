#pragma once
/* Shared helpers between the X11 capture and input backends. */
#include <X11/Xlib.h>
#include <stdbool.h>

#include "tr_capture.h"

/* Open the X display named by DISPLAY after one-time Xlib setup. */
Display *tr_x11_open(void);
/* Enumerate XRandR monitors on an already-open connection. */
int tr_x11_list_displays_dpy(Display *dpy, tr_display_t *out, int max_out);
/* Resolve display_id (NULL/"" = primary) to its geometry. */
bool tr_x11_resolve_display(Display *dpy, const char *display_id, tr_display_t *out);
