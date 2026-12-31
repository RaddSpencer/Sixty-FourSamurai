// Widescreen: full-screen pictures carried on past the 4:3 screen (NOTES.md, "Full-screen pictures in widescreen").
//
// The games' full-screen pictures are 512 columns wide and stop there. What the margins show is made here from the
// picture itself, when it is first shown: small patches of the texture near its edge are laid out so that they join
// without a visible seam (image quilting), and are relit so that the picture's light carries on into the dark: the
// round spotlight of Warriors Rage's paper pictures stays round. The result is a map ("this margin pixel is that
// picture pixel, times this light"), so palette changes, fades, slides and splits of the picture apply to it too.
// No picture data is stored with the program.
#pragma once
#include <stdint.h>
#include <memory>
#include <vector>

constexpr int PIC_W = 512, PIC_M = 200;   // the picture's width; margin columns made on each side

struct PicExtension {
    int h = 0;                            // rows
    int sides = 0;                        // bit 0 left, bit 1 right
    uint32_t ready_frame = 0;
    // [side][y * PIC_M + k], k = 0 beside the picture: the source pixel (x | y << 16) and its light (1024 = as is)
    std::vector<uint32_t> src[2];
    std::vector<uint16_t> gain[2];        // 3 per pixel: red, green, blue
};

// The extension for a picture (rgb: PIC_W x h, 0x00RRGGBB), or nullptr while it is still being made on another thread.
// key: names the picture; sides: which sides are to be made.
std::shared_ptr<const PicExtension> pic_extension(uint64_t key, const uint32_t* rgb, int h, int sides, uint32_t frame);
