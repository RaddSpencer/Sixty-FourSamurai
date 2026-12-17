// Included inside video3d.cpp after the matrix helpers. SS64 only.
#pragma once
namespace ss64_camera {
struct Point {
    float v[3];
    Point operator+(const Point& b) const {return {{v[0]+b.v[0],v[1]+b.v[1],v[2]+b.v[2]}};}
    Point operator-(const Point& b) const {return {{v[0]-b.v[0],v[1]-b.v[1],v[2]-b.v[2]}};}
};

// SS64's fighter packets already contain R * (world - eye). The hardware
// camera matrix has R but no eye translation. R transpose restores world axes.
static Point unrotate(const float* v) {
    return {{vecDotProduct(m_cameraMatrix,v),vecDotProduct(m_cameraMatrix+4,v),
             vecDotProduct(m_cameraMatrix+8,v)}};
}

// The active fight camera stores eye XYZ followed by the look-at point.
// Read native 32-bit emulated words without aliasing or changing game state.
// Packet translations are signed 1.15, while the camera is in game units.
static bool read_origin(Point& origin) {
    constexpr u32 eye=0x8001CE00u;
    for(int i=0;i<3;++i){
        const u32 bits=mem_r32(eye+4*i);
        float value;
        std::memcpy(&value,&bits,sizeof(value));
        if(!std::isfinite(value))return false;
        origin.v[i]=value/32768.f;
    }
    return true;
}
}
