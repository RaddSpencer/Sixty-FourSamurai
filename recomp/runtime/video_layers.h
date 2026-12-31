// The 2D picture split around the 3D layer, for the high-resolution renderer (video.cpp -> hd3d.cpp).
#pragma once
#include <stdint.h>

constexpr int HD_WIDE_MARGIN = 200;                       // extra 2D columns each side (enough for 21:9)
constexpr int HD_LAYER_MAX_W = 512 + 2 * HD_WIDE_MARGIN;

struct HdLayers {
    int width, margin;        // the layers are `width` x 448; the arcade's 512 columns start at `margin`
                              // (512 and 0 normally; HD_LAYER_MAX_W and HD_WIDE_MARGIN for widescreen)
    bool arena;               // a perspective floor is on screen (fights and the style intros)
    bool wide2d;              // a flat screen listed for widescreen (GameInfo::wide_screens)
    const uint32_t* below;    // 0x00RRGGBB: everything the hardware draws before the 3D
    const uint32_t* over;     // 0xAARRGGBB: everything drawn after the 3D. A = how it combines:
                              //   0xFF opaque, 0xC0 50% blend, 0x80 additive, 0x00 nothing
    const uint32_t* pal_3d;   // 0x10000 entries 0x00RRGGBB: the 16-brightness 3D palette
    float add3d[3];           // what the 3D's fade adds to each colour (-1..1), already in pal_3d
    uint32_t palbase;         // 0x800 when tcram 0x4C bit 16 selects the upper 3D palette half
    int xscroll;              // 3D buffer horizontal offset (MAME fbscroll)
    bool enable3d;            // false when fbcontrol[0] bit 0 hides the 3D
    int fine;                 // > 0: the layers are also there this many times as fine, for a frame with something
    int fine_w, fine_margin;  // magnified, turned or between pixels (video.cpp): fine_w x (448 * fine), and how many
    const uint32_t *below_f, *over_f;     // arcade columns there are each side
    const float* glow;        // the light of slashes, fire, lightning (video.cpp glow_build), or null: HD_GLOW_W x (2 *
                              // HD_GLOW_H) RGBA: the soft glow round them, then, below it, the light they throw
};

constexpr int HD_GLOW_CELL = 4, HD_GLOW_W = HD_LAYER_MAX_W / HD_GLOW_CELL, HD_GLOW_H = 448 / HD_GLOW_CELL;   // (arcade pixels to a cell)

// Widescreen: draw the 2D layers with HD_WIDE_MARGIN extra columns each side from the next frame on.
// hud_shift > 0 ("HUD at the screen edges"): in the front layer, the fight display's left-hand and
// right-hand parts are drawn that many pixels further out (video.cpp, hud_shift_for). Pass 0
// whenever the frame isn't being shown wide.
void video_set_wide_layers(bool on, int hud_shift);

// Finer 2D layers from the next frame on: how many times (0 = none), arcade columns each side, Scale2x edges.
void video_set_fine_layers(int times, int margin, bool smoothed);

// Fill in this frame's layers. false = the frame can't be split (screen off, etc.): show the
// normal 512x448 picture instead.
bool video_hd_layers(HdLayers* out);

// Clean screenshots: compose the current frame's layers again without the tilemap layers in hide_mask (0 = all
// of them, as they were); for the high-resolution renderer only. Or leave them out of the next frame drawn.
void video_recompose(int hide_mask);
void video_hide_layers_next(int hide_mask);

// Install the high-resolution renderer into the front end's presenter (hd3d.cpp).
void hd3d_install(void);
