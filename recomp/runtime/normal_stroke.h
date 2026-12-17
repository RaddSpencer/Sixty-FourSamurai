#pragma once
// Shared six-pose thrust from normal_trails.h (family seven). The native
// 3D strip and cuts across foreground card sprites use the same contour.
namespace normal_stroke {
struct Stroke { float back,front,radius,offset; };
constexpr Stroke phases[]={
    {-151,23,22,10}, {-207,32,34,7}, {-249,38,48,5},
    {-274,39,57,5}, {-259,18,32,4}, {-255,-60,10,1}
};
constexpr float taper(float t){return 4.f*t*(1.f-t)*(.66f+.60f*t);}
}
