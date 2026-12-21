#include "capture/tr_capture_alt.h"
#include "input/tr_input_alt.h"
#ifdef TAILREMOTE_HAS_X11
#include "x11/tr_x11.h"
#endif

#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool tr_portal_selected(void) {
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    const char *display = getenv("WAYLAND_DISPLAY");
    const char *hypr = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    return desktop && !strcasecmp(desktop, "KDE") && display && *display && !(hypr && *hypr);
}

#ifdef TAILREMOTE_HAS_X11
/* TAILREMOTE_BACKEND=x11 forces X11; otherwise use it on a plain X display
 * (DISPLAY set, no Wayland compositor), such as a headless Xvfb. */
bool tr_x11_selected(void) {
    const char *forced = getenv("TAILREMOTE_BACKEND");
    if (forced && *forced) return !strcasecmp(forced, "x11");
    const char *x = getenv("DISPLAY");
    const char *wl = getenv("WAYLAND_DISPLAY");
    return x && *x && !(wl && *wl);
}
#endif

bool tr_portal_backend_active(void) {
#ifdef TAILREMOTE_HAS_X11
    if (tr_x11_selected()) return false;
#endif
    return tr_portal_selected() && tr_display_portal_ops() != NULL;
}

const tr_capture_alt_ops_t *tr_capture_alt_active(void) {
#ifdef TAILREMOTE_HAS_X11
    if (tr_x11_selected()) return tr_capture_x11_ops();
#endif
    return tr_portal_selected() ? tr_capture_portal_ops() : NULL;
}

const tr_display_alt_ops_t *tr_display_alt_active(void) {
#ifdef TAILREMOTE_HAS_X11
    if (tr_x11_selected()) return tr_display_x11_ops();
#endif
    return tr_portal_selected() ? tr_display_portal_ops() : NULL;
}

const tr_input_alt_ops_t *tr_input_alt_active(void) {
#ifdef TAILREMOTE_HAS_X11
    if (tr_x11_selected()) return tr_input_x11_ops();
#endif
    return tr_portal_selected() ? tr_input_portal_ops() : NULL;
}
