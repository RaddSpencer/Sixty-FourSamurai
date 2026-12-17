#pragma once
#include "hd3d.h"

namespace koyoku {
// Local YZ circle fitted to the outer edge, stroke width and angular extent.
struct Pose { float y,z,radius,width,start,end; };
inline constexpr Pose poses[]={
    {-109,90, 99, 44,-1.65f,.05f}, {-81,84,159, 75,-1.54f,.25f},
    {-24,94,202,115,-1.32f,.67f}, {41,73,277,148,-1.01f,1.22f},
    {85,72,305,164,-.84f,2.00f}, {90,61,316,167,-.55f,2.58f},
    {97,67,316,168,-.42f,2.67f}, {105,68,316,165,-.23f,2.73f},
    {102,63,313,163,-.07f,2.75f}, {107,49,304,144,.23f,2.80f},
    {118,46,295,139,.37f,2.88f}, {97,46,308,124,.68f,2.89f},
    {95,44,308,108,1.20f,2.92f}, {108,29,292,83,1.41f,2.97f},
    {159,-26,216,59,1.68f,3.23f}, {177,-77,159,36,2.f,3.42f},
    {125,-6,238,9,2.53f,3.20f}
};
static_assert(sizeof(poses)/sizeof(*poses)==count);
}
