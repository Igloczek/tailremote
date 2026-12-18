#include "capture/tr_capture_alt.h"
#include "input/tr_input_alt.h"

#include <stdlib.h>
#include <strings.h>

static bool tr_portal_selected(void) {
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    const char *display = getenv("WAYLAND_DISPLAY");
    const char *hypr = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    return desktop && !strcasecmp(desktop, "KDE") && display && *display && !(hypr && *hypr);
}

const tr_capture_alt_ops_t *tr_capture_alt_active(void) {
    return tr_portal_selected() ? tr_capture_portal_ops() : NULL;
}

const tr_display_alt_ops_t *tr_display_alt_active(void) {
    return tr_portal_selected() ? tr_display_portal_ops() : NULL;
}

const tr_input_alt_ops_t *tr_input_alt_active(void) {
    return tr_portal_selected() ? tr_input_portal_ops() : NULL;
}
