#pragma once

// Game-space rendering inputs, snapshotted with the corresponding HD triangles.
// No pointers to live game state are used during presentation or pause.
namespace gekko {
struct Pose {
    float clip[16], eye[3], seconds;
    int left, top, right, bottom;
    int waveStep; // -1 for a full-detail single jet
};
// With four loops of shaft frames 7..10 a wave lasts 31 samples.
// The middle spans the sustained hit, then the native tiles change to spray.
constexpr float waveTime[]={
    .040f,.065f,.094f,.126f,.159f,.192f,.222f,
    .244f,.259f,.272f,.284f,.294f,.304f,.314f,.324f,
    .334f,.344f,.354f,.364f,.374f,.384f,.394f,.404f,
    .438f,.477f,.525f,.585f,.655f,.738f,.841f,.970f};
constexpr int waveSteps=sizeof(waveTime)/sizeof(float);
constexpr int limit=8;
struct Group { Pose jets[limit]; int count; bool overflow; };
struct Bounds { float l=10,t=10,r=-10,b=-10; };
struct Frame { Group side[2]; Bounds fighter[2]; };
inline Frame pending{}, picture{};
}
