// Genjuro, Slash Sanrensatsu. Reverse Koyokujin into a descending cut.
#pragma once
namespace sanren_rin {
constexpr u32 sword=0x130F3C;
static int select(u16 flags){
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64") &&
        !std::getenv("SS64_ORIGINAL_TRAILS") && !std::getenv("SS64_NO_SANREN");
    if(!on || !(flags&8))return -1;
    const unsigned side=(flags>>8)&1;
    const u32 base=0x8003DBD0u+side*0x2D8;
    if(hw_read8(base+3)!=2 || hw_read8(base+9)!=0 ||
       u16(mem_r32(base+0x70))!=0x85B0 || mem_r32(base+0x84)!=0x8026DAD2 ||
       normal_fx::anchors[side].count!=2)return -1;
    struct Clock {u32 start=0,last=0;};
    static Clock clock[2];
    auto& c=clock[side];
    const u32 now=hw_frame_number();
    if(!c.last || now-c.last>3)c.start=now;
    c.last=now;
    // Script DAD2 is selected one pose before the blade sweeps forward.
    constexpr int timing[]={-1,1,3,4,5,7,9,11,12,14,15};
    const unsigned age=(now-c.start)/2;
    if(age>=sizeof(timing)/sizeof(timing[0]) || timing[age]<0)return -1;
    static const bool trace=std::getenv("SS64_TRACE_SANREN")!=nullptr;
    if(trace)fprintf(stderr,"[rin] %u P%u %u %06X\n",now,side+1,age,
                    koyoku_mesh::first+timing[age]*koyoku_mesh::stride);
    return timing[age];
}

static void attach(float* m,unsigned side,int phase){
    // The brush is defined in local YZ around a different centre per
    // pose. Reflect its rise, then tilt the arc into the overhead swing.
    const auto& brush=koyoku::poses[phase];
    const auto& torso=normal_fx::anchors[side];
    const float tipX=m[12]*32768.f+165.f*m[0]-76.f*m[4]-16.f*m[8];
    const float direction=tipX>=torso.v[0]*16384.f?1.f:-1.f;
    // Fighter packets normally include the camera rotation. Project the
    // reach of the sword hand onto the stage floor in the same coordinates.
    const float worldUp[]={0.f,1.f,0.f};
    const float* up=(m_dl_upload & 0x400)?worldUp:m_cameraMatrix+4;
    float forward[3];
    for(int i=0;i<3;++i)forward[i]=32768.f*m[12+i]-16384.f*torso.v[i];
    const float lift=vecDotProduct(forward,up);
    for(int i=0;i<3;++i)forward[i]-=lift*up[i];
    const float len=std::sqrt(vecDotProduct(forward,forward));
    if(len>1.f)for(float& v:forward)v/=len;
    else {forward[0]=direction;forward[1]=forward[2]=0.f;}

    constexpr float tilt=.79f, scale=.625f;
    const float co=std::cos(tilt),si=std::sin(tilt);
    const float y[3]={direction*si*scale,-co*scale,0.f};
    const float z[3]={direction*co*scale,si*scale,0.f};
    const float origin[3]={direction*68.f,56.f,52.f};
    for(int i=0;i<3;++i){
        m[i]=i==2?scale:0.f;
        m[4+i]=y[i];m[8+i]=z[i];
        // Lift the centre as the radius grows to keep the foot of the arc clear.
        const float shift=55.f*forward[i]+42.f*up[i];
        m[12+i]=.5f*torso.v[i]+(origin[i]+shift-brush.y*y[i]-brush.z*z[i])/32768.f;
    }
}
}
