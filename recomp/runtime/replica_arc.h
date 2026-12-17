// Galford, Replica Attack (63214+A/B). Attach an instance of the existing
// normal AB crescent to the drawn sword. No modifications to game packets.
#pragma once
namespace replica_arc {
constexpr u32 sword=0x131302;
constexpr u32 first=normal_fx::first+18*normal_fx::stride; // 07B99D..07B9C0

static int select(u16 flags,const float* weapon){
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64") &&
        !std::getenv("SS64_ORIGINAL_TRAILS") && !std::getenv("SS64_NO_REPLICA_ARC");
    if(!on || !(flags&8))return -1;
    const unsigned player=(flags>>8)&1;
    const u32 base=0x8003DBD0u+player*0x2D8;
    if(hw_read8(base+3)!=4 || u16(mem_r32(base+0x70))!=0x8284)return -1;
    const u32 script=mem_r32(base+0x84);
    if(script!=0x8026AD26 && script!=0x8026AD2A)return -1;
    // Discard the smoke and airborne setup. Only the tucked roll turns
    // the sword outward, away from the center of the torso.
    const auto& torso=normal_fx::anchors[player];
    if(torso.count!=2)return -1;
    float x=0,y=0;
    for(int i=0;i<3;++i){
        const float d=(torso.v[i]*.5f-weapon[12+i])*32768.f;
        x+=d*weapon[i];y+=d*weapon[4+i];
    }
    if(x>-40.f)return -1;
    struct Clock {u32 start=0,last=0;};
    static Clock clocks[2];
    auto& c=clocks[player];
    const u32 now=hw_frame_number();
    if(!c.last || now<c.last || now-c.last>3)c.start=now;
    c.last=now;
    constexpr int poses[]={0,1,2,2,2,2,3,3,4,5};
    const unsigned age=(now-c.start)/2;
    const int phase=poses[std::min(age,9u)];
    static const bool trace=std::getenv("SS64_TRACE_REPLICA")!=nullptr;
    if(trace)fprintf(stderr,"[replica] %u P%u %06X age=%u torso=%.1f,%.1f\n",
        now,player+1,first+phase*normal_fx::stride,age,x,y);
    return phase;
}

// Map the existing strip's two tips and crest to three points of the
// sweep in weapon space. Both mirrored flips inherit the live sword basis.
static void attach(float* weapon,int profile){
    using normal_fx::Point;
    constexpr float anchor[3]{};
    const auto point=[&](float t){return normal_fx::Strip::crescent(profile,t,0.f,anchor);};
    const Point a=point(0),b=point(.5f)-a,c=point(1)-a;
    const float det=b.x*c.y-b.y*c.x;
    constexpr float span[]={78,121,163,158,123,80};
    const float angle=span[profile-6]*.01745329252f;
    constexpr Point tip{146,-13},pivot{-90,32};
    const Point arm=tip-pivot;
    const auto offset=[&](float r){
        const float co=std::cos(r),si=std::sin(r);
        return Point{arm.x*co-arm.y*si,arm.x*si+arm.y*co}-arm;
    };
    const Point mid=offset(.5f*angle),end=offset(angle);
    const Point u=(mid*c.y-end*b.y)*(1.f/det);
    const Point v=(end*b.x-mid*c.x)*(1.f/det);
    const Point origin=tip-u*a.x-v*a.y;
    const float mount[16]={0,0,1,0, u.x,u.y,0,0, v.x,v.y,0,0,
                           origin.x/32768.f,origin.y/32768.f,1.f/32768.f,1};
    matmul4(weapon,weapon,mount);
}
} // namespace replica_arc
