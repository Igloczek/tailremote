#pragma once

#include "portal/tr_portal.h"
#include <stdlib.h>

typedef struct tr_geometry tr_geometry_t;

/* Different fractional rounding rules can cause a one-pixel difference. */
static inline bool tr_geometry_matches(const tr_portal_stream_t *stream,
                                       int x, int y, int width, int height) {
    return width > 0 && height > 0 && stream->width > 0 && stream->height > 0 &&
           llabs((long long)stream->x - x) <= 1 && llabs((long long)stream->y - y) <= 1 &&
           llabs((long long)stream->width - width) <= 1 && llabs((long long)stream->height - height) <= 1;
}

tr_geometry_t *tr_geometry_create(void);
bool tr_geometry_valid(tr_geometry_t *g, const tr_portal_stream_t *streams, int count);
void tr_geometry_destroy(tr_geometry_t *g);
