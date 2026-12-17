#pragma once
// Presentation only. The controller and renderer share a process-local
// signed level. Never put this setting in game RAM or save data.
namespace trail_opacity {
constexpr int step_percent = 5, limit = 100 / step_percent;
constexpr int default_level = 6;
inline int level = default_level;
inline int percent() { return 100 + level * step_percent; }
inline float factor() { return percent() / 100.f; }
inline void step(int delta) {
    const int next = level + delta;
    level = next < -limit ? -limit : next > limit ? limit : next;
}
}
