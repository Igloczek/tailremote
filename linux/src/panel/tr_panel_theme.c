#include "tr_panel_view.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool tr_panel_kde_config_dir(char *buf, size_t size) {
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    if (!desktop || !strstr(desktop, "KDE")) return false;
    const char *base = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    if (!base || base[0] != '/') base = NULL;
    if (!base && (!home || !*home)) return false;
    int n = snprintf(buf, size, "%s%s", base ? base : home, base ? "" : "/.config");
    return n > 0 && (size_t)n < size;
}

bool tr_panel_read_kde_colors(const char *path, tr_omarchy_theme_t *out) {
    FILE *file = fopen(path, "r");
    if (!file) return false;
    tr_omarchy_theme_t theme = { .theme_name = "KDE" };
    char line[512], section[64] = "";
    while (fgets(line, sizeof(line), file)) {
        if (line[0] == '[') {
            section[0] = 0;
            (void)sscanf(line, "[%63[^]]", section);
            continue;
        }
        unsigned r, g, b;
        char key[64], extra;
        if (sscanf(line, "%63[^=]=%3u, %3u, %3u %c", key, &r, &g, &b, &extra) != 4 ||
            r > 255 || g > 255 || b > 255) continue;
        char *dest = NULL;
        if (!strcmp(section, "Colors:Window")) {
            if (!strcmp(key, "BackgroundNormal")) dest = theme.bg;
            if (!strcmp(key, "ForegroundNormal")) dest = theme.fg;
            if (!strcmp(key, "ForegroundPositive")) dest = theme.color2;
            if (!strcmp(key, "ForegroundNegative")) dest = theme.color1;
            if (!strcmp(key, "ForegroundNeutral")) dest = theme.color3;
        } else if (!strcmp(key, "BackgroundNormal")) {
            if (!strcmp(section, "Colors:Selection")) dest = theme.accent;
            if (!strcmp(section, "Colors:View")) dest = theme.surface;
        }
        if (dest) snprintf(dest, sizeof(theme.bg), "#%02x%02x%02x", r, g, b);
    }
    fclose(file);
    if (!theme.bg[0] || !theme.fg[0]) return false;
    theme.detected = true;
    *out = theme;
    return true;
}

void tr_panel_read_theme(tr_omarchy_theme_t *out) {
    char dir[PATH_MAX], path[PATH_MAX];
    if (tr_panel_kde_config_dir(dir, sizeof(dir)) &&
        snprintf(path, sizeof(path), "%s/kdeglobals", dir) < (int)sizeof(path) &&
        tr_panel_read_kde_colors(path, out)) return;
    (void)tr_omarchy_read_theme(out);
}
