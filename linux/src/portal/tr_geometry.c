#include "portal/tr_geometry.h"
#include "portal/tr_portal.h"
#include "xdg-output-unstable-v1-client-protocol.h"

#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <wayland-client.h>

/* The portal returns a snapshot of logical monitor geometry at Start.
 * KWin can resize an output afterwards or change the scale without changing
 * the video size. Check the authorized layout before sending input. */
typedef struct {
    struct wl_output *output;
    struct zxdg_output_v1 *xdg;
    int x, y, width, height;
    uint32_t name;
    bool positioned;
} monitor_t;

struct tr_geometry {
    struct wl_display *display;
    struct wl_registry *registry;
    struct zxdg_output_manager_v1 *manager;
    monitor_t monitors[TR_PORTAL_MAX_STREAMS];
    unsigned count;
    bool invalid;
};

static void global(void *data, struct wl_registry *registry, uint32_t name,
                   const char *interface, uint32_t version) {
    (void)version;
    tr_geometry_t *g = data;
    if (!strcmp(interface, "zxdg_output_manager_v1") && !g->manager) {
        g->manager = wl_registry_bind(registry, name, &zxdg_output_manager_v1_interface, 1);
    } else if (!strcmp(interface, "wl_output") && g->count < TR_PORTAL_MAX_STREAMS) {
        struct wl_output *output = wl_registry_bind(registry, name, &wl_output_interface, 1);
        if (output) g->monitors[g->count++] = (monitor_t){ .output = output, .name = name };
    }
}

static void removed(void *data, struct wl_registry *registry, uint32_t name) {
    (void)registry;
    tr_geometry_t *g = data;
    for (unsigned i = 0; i < g->count; i++)
        if (g->monitors[i].name == name) g->invalid = true;
}

static void position(void *data, struct zxdg_output_v1 *output, int32_t x, int32_t y) {
    (void)output;
    monitor_t *m = data;
    m->x = x;
    m->y = y;
    m->positioned = true;
}

static void size(void *data, struct zxdg_output_v1 *output, int32_t width, int32_t height) {
    (void)output;
    monitor_t *m = data;
    m->width = width;
    m->height = height;
}

static void done(void *data, struct zxdg_output_v1 *output) {
    (void)data; (void)output;
}

static const struct wl_registry_listener registry_listener = { global, removed };
static const struct zxdg_output_v1_listener output_listener = {
    .logical_position = position, .logical_size = size, .done = done,
};

void tr_geometry_destroy(tr_geometry_t *g) {
    if (!g) return;
    for (unsigned i = 0; i < g->count; i++) {
        if (g->monitors[i].xdg) zxdg_output_v1_destroy(g->monitors[i].xdg);
        wl_output_destroy(g->monitors[i].output);
    }
    if (g->manager) zxdg_output_manager_v1_destroy(g->manager);
    if (g->registry) wl_registry_destroy(g->registry);
    if (g->display) wl_display_disconnect(g->display);
    free(g);
}

tr_geometry_t *tr_geometry_create(void) {
    tr_geometry_t *g = calloc(1, sizeof(*g));
    if (!g) return NULL;
    g->display = wl_display_connect(NULL);
    if (!g->display) goto fail;
    g->registry = wl_display_get_registry(g->display);
    if (!g->registry) goto fail;
    wl_registry_add_listener(g->registry, &registry_listener, g);
    if (wl_display_roundtrip(g->display) < 0 || !g->manager) goto fail;
    for (unsigned i = 0; i < g->count; i++) {
        monitor_t *m = &g->monitors[i];
        m->xdg = zxdg_output_manager_v1_get_xdg_output(g->manager, m->output);
        if (!m->xdg) goto fail;
        zxdg_output_v1_add_listener(m->xdg, &output_listener, m);
    }
    if (wl_display_roundtrip(g->display) < 0) goto fail;
    return g;
fail:
    tr_geometry_destroy(g);
    return NULL;
}

bool tr_geometry_valid(tr_geometry_t *g, const tr_portal_stream_t *streams, int count) {
    if (!g) return false;
    struct pollfd fd = { .fd = wl_display_get_fd(g->display), .events = POLLIN };
    while (poll(&fd, 1, 0) > 0) {
        if (!(fd.revents & POLLIN) || wl_display_dispatch(g->display) < 0) return false;
    }
    if (g->invalid) return false;
    for (int i = 0; i < count; ++i) {
        bool match = false;
        for (unsigned j = 0; j < g->count; ++j) {
            monitor_t *m = &g->monitors[j];
            if (m->positioned && tr_geometry_matches(&streams[i], m->x, m->y, m->width, m->height)) {
                match = true;
                break;
            }
        }
        if (!match) return false;
    }
    return true;
}
