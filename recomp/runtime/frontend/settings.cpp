// Player settings (settings.ini).
//
// Adapted from ReLayer (port/ui/settings.c), Copyright (c) 2026 The ReLayer project, MIT License
// (see LICENSE-ReLayer.txt in this folder).
#include "settings.h"
#include <cstddef>
#include <cstdio>
#include <cstring>

Settings g_settings;

void settings_defaults(Settings* s) {
    memset(s, 0, sizeof *s);
    s->window_size = 2;            // 1195x896: two screen lines per arcade line
    s->enhanced = 1;
    s->cel = 0;                    // off: as the arcade
    s->models = 1;                 // only does anything when there are files in models/
    s->cloth = 1;
    s->glow = 1;
    s->volume = 100;
    s->soundtrack = SOUNDTRACK_ORIGINAL;   // only does anything when there are files in music/
    s->arranged_volume = 60;
    s->debug_background = 0x000000;
    s->skip_boot = 1;
    s->char_themes = 0;            // off: as the arcade
    s->viewer_rot_zero = 0;
    s->fights_60fps = 0;
    s->mirror_left = 0;
    s->versus_reselect = 1;        // on: both pick again after each versus match (user, 2026-11-29)
    s->viewer_no_shadow = 0;
    s->unlock_silber = 1;         // like ReLayer's "unlock all characters": on unless the player wants to earn him
    s->region = REGION_USA;        // English by default; Japanese stays selectable
    s->online_delay = 2;
    s->online_port = 7600;
}

int settings_quality_scale(int q) {
    static const int k[] = {0, 2, 3, 4, 6, 8};
    return q >= 0 && q < 6 ? k[q] : 0;
}

const char* settings_region_bios(int region) {
    switch (region) {
    case REGION_JAPAN: return "brom1.bin";
    case REGION_WORLD: return "bios_export.bin";
    default: return "bios_us.bin";
    }
}

static const struct { const char* key; size_t ofs; int lo, hi; } k_fields[] = {
    {"display_mode", offsetof(Settings, display_mode), 0, 2},
    {"window_size", offsetof(Settings, window_size), 0, 5},
    {"monitor", offsetof(Settings, monitor), 0, 16},
    {"picture_shape", offsetof(Settings, aspect), 0, 3},
    {"widescreen_hud_edges", offsetof(Settings, hud_edges), 0, 1},
    {"enhanced_graphics", offsetof(Settings, enhanced), 0, 1},
    {"quality", offsetof(Settings, quality), 0, 5},
    {"screen_filter", offsetof(Settings, filter), 0, 3},
    {"layers_2d", offsetof(Settings, layers2d), 0, 4},
    {"cel_shading", offsetof(Settings, cel), 0, 1},
    {"replacement_models", offsetof(Settings, models), 0, 2},
    {"moving_clothes", offsetof(Settings, cloth), 0, 1},
    {"effect_glow", offsetof(Settings, glow), 0, 1},
    {"frame_pacing", offsetof(Settings, pacing), 0, 1},
    {"graphics_card", offsetof(Settings, gpu), 0, 16},
    {"show_fps", offsetof(Settings, show_fps), 0, 1},
    {"volume", offsetof(Settings, volume), 0, 100},
    {"mute", offsetof(Settings, mute), 0, 1},
    {"arranged_soundtrack", offsetof(Settings, soundtrack), 0, 2},   // (was on / off: 0 and 1 keep their meaning)
    {"arranged_volume", offsetof(Settings, arranged_volume), 0, 100},
    {"single_player_themes", offsetof(Settings, char_themes), 0, 1},
    {"skip_startup", offsetof(Settings, skip_boot), 0, 1},
    {"viewer_rot_zero", offsetof(Settings, viewer_rot_zero), 0, 1},
    {"fights_60fps", offsetof(Settings, fights_60fps), 0, 1},
    {"mirror_left", offsetof(Settings, mirror_left), 0, 1},
    {"versus_reselect", offsetof(Settings, versus_reselect), 0, 1},
    {"viewer_no_shadow", offsetof(Settings, viewer_no_shadow), 0, 1},
    {"debug_background", offsetof(Settings, debug_background), 0, 0xFFFFFF},
    {"unlock_silber", offsetof(Settings, unlock_silber), 0, 1},
    {"region", offsetof(Settings, region), 0, REGION_COUNT - 1},
    {"online_delay", offsetof(Settings, online_delay), 0, 6},
    {"online_port", offsetof(Settings, online_port), 1024, 65535},
};

// The one setting that is text: an address for online play. Only the characters an address can have are kept.
static void set_address(Settings* s, const char* v) {
    size_t n = 0;
    for (; *v && n + 1 < sizeof s->online_address; v++) {
        const char c = *v;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == ':' || c == '-') s->online_address[n++] = c;
        else if (c >= 'A' && c <= 'Z') s->online_address[n++] = (char)(c + 32);
    }
    s->online_address[n] = 0;
}
void settings_set_address(Settings* s, const char* v) { set_address(s, v); }

static int set_field(Settings* s, const char* key, int v) {
    for (auto& f : k_fields)
        if (!strcmp(key, f.key)) {
            if (v < f.lo) v = f.lo;
            if (v > f.hi) v = f.hi;
            *(int*)((char*)s + f.ofs) = v;
            return 1;
        }
    return 0;
}

int settings_set(Settings* s, const char* kv) {
    char key[64];
    int v;
    char text[128];
    if (sscanf(kv, " %63[^= ] = %127s", key, text) == 2 && !strcmp(key, "online_address")) { set_address(s, text); return 1; }
    if (sscanf(kv, " %63[^= ] = %d", key, &v) != 2) return 0;
    return set_field(s, key, v);
}

int settings_load(Settings* s, const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        settings_set(s, line);
    }
    fclose(f);
    return 1;
}

int settings_save(const Settings* s, const char* path) {
    FILE* f = fopen(path, "w");
    if (!f) return 0;
    fprintf(f, "# Game settings (written by the in-game menu: Tab / Esc, or Back + Start on a pad)\n"
               "# region: 0 Japan (Japanese), 1 USA (English), 2 World (English)\n");
    for (auto& k : k_fields) fprintf(f, "%s = %d\n", k.key, *(const int*)((const char*)s + k.ofs));
    if (s->online_address[0]) fprintf(f, "online_address = %s\n", s->online_address);
    fclose(f);
    return 1;
}
