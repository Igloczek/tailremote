#include "panel/tr_panel_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); abort(); } } while (0)

static void test_unified_share_layout(void) {
    tr_panel_state_t st = {0};
    snprintf(st.url, sizeof(st.url), "https://host.example.ts.net:7443");
    tr_layout_t layout;
    for (int direct = 0; direct <= 1; ++direct) {
        st.direct_enabled = direct;
        tr_panel_compute_layout(TR_PANEL_MIN_W, TR_PANEL_MIN_H, &st, &layout);
        CHECK(tr_panel_hit_test(&layout, &st, 0, layout.width / 2.0, 23).kind == TR_HIT_HEADER_DRAG);
        CHECK(tr_panel_hit_test(&layout, &st, 0, layout.copy_btn.x + 2,
                                layout.copy_btn.y + 2).kind == TR_HIT_COPY_BTN);
    }
    st.url[0] = 0;
    CHECK(tr_panel_show_direct(&st));
    st.direct_enabled = false;
    st.tailscale_missing = true;
    CHECK(tr_panel_show_direct(&st));
}

static void test_kde_colors(void) {
    char dir[] = "/tmp/tailremote-colors-XXXXXX";
    CHECK(mkdtemp(dir));
    setenv("XDG_CONFIG_HOME", dir, 1);
    setenv("XDG_CURRENT_DESKTOP", "KDE", 1);
    tr_wl_panel_t panel = {0};
    tr_panel_theme_watch_init(&panel);
    char path[128];
    snprintf(path, sizeof(path), "%s/kdeglobals", dir);
    FILE *f = fopen(path, "w");
    CHECK(f != NULL);
    fputs("[Colors:Window]\nBackgroundNormal=255,255,255\nForegroundNormal=36,36,36\n"
          "ForegroundNegative=999,0,0\n[Colors:View]\nBackgroundNormal=240,240,240\n"
          "[Colors:Selection]\nBackgroundNormal=49,91,239\n", f);
    fclose(f);
    tr_panel_theme_watch_handle(&panel);
    CHECK(panel.dirty);
    tr_omarchy_theme_t theme = panel.theme;
    close(panel.inotify_fd);
    unlink(path);
    rmdir(dir);
    CHECK(!strcmp(theme.bg, "#ffffff") && !strcmp(theme.fg, "#242424"));
    CHECK(!strcmp(theme.accent, "#315bef") && !theme.color1[0]);
    tr_palette_t pal;
    tr_panel_build_palette(&theme, &pal);
    CHECK(pal.is_light && pal.surface.r == 240.0 / 255.0);
}

int main(void) {
    test_unified_share_layout();
    test_kde_colors();
    return 0;
}
