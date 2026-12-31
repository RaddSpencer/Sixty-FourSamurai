// The loose clothes and hair of a replacement model (models3d.h), moved by weight, swing and the body under them.
// Picture only: the game neither knows nor is changed.
#pragma once
#include "models3d.h"

// How far a place (upright pose, game units) is outside a body part (negative: inside), and the way out.
float cloth3d_outside(const ClothShape& s, const float* p, float* way);
// Move the clothes of one picture's figures on to `frame` (the board's picture count) and set each ModelPose::drift. The
// results stay valid until the next call. on = false: as the body takes them.
void cloth3d_update(std::vector<ModelPose>& poses, uint32_t frame, bool on);
