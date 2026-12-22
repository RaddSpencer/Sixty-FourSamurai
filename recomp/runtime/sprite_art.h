// Pictures that stand in for a game's own sprites (game.h sprite_picture; drawn by video.cpp in the sprite's place,
// size, depth and blending, at the arcade's resolution).
#pragma once
#include <stdint.h>
#include <vector>

struct SpritePicture {
    int w = 0, h = 0;              // in the sprite's own pixels (h = 0: leave the sprite out)
    std::vector<uint32_t> px;      // 0xAARRGGBB; drawn where A >= 0x80
    bool indexed = false;          // px: 0xFF0000II, II = a colour of the replaced sprite's own palette bank
};
// Load a PNG beside the exe ("portraits/deku.png"), reduced or enlarged to w x h. false: no such file.
bool sprite_art_load(const char* file, int w, int h, SpritePicture& out);
// A picture made of the game's own 16x16 tiles (8bpp numbers, row by row), in the colours of the sprite it replaces.
bool sprite_art_tiles(const uint32_t* tiles, int cols, int rows, SpritePicture& out);
