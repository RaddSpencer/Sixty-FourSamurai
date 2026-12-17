// Slash Genjuro: render his standing B under the first two intact cards.
#pragma once
namespace sanren_sweep {
constexpr u32 first=normal_fx::first+12*normal_fx::stride; // 07B973..07B996
struct Cue {u32 start=0; float dir=0;};
static Cue cues[2];

// The move also runs on block. Only start when the matching card is drawn.
static bool card(unsigned side,bool second){
    const auto* slots=hw_phys_words(0x20000000);
    const u32 tile=second?0x337240:0x335A40;
    for(unsigned i=0;i<0xc000/4;i+=8){
        const u32* s=slots+i;
        if((s[4]&0xffffff)==tile && ((s[3]>>17)&1)==side && s[1] &&
           (s[2]&0x1ff)==(second?0x55u:0x45u))return true;
    }
    return false;
}
static int select(u16 flags,const float* m){
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64") &&
        !std::getenv("SS64_ORIGINAL_TRAILS") && !std::getenv("SS64_NO_SANREN");
    if(!on || !(flags&8))return -1;
    const unsigned side=(flags>>8)&1;
    const u32 base=0x8003DBD0u+side*0x2D8;
    const auto& torso=normal_fx::anchors[side];
    if(hw_read8(base+3)!=2 || hw_read8(base+9)!=0 || torso.count!=2)return -1;
    const auto action=u16(mem_r32(base+0x70));
    const u32 script=mem_r32(base+0x84);
    const bool second=action==0x85AE && script==0x8026EDD2;
    if(!second && !(action==0x0022 && script==0x8026D912))return -1;
    auto& c=cues[side];
    const u32 now=hw_frame_number();
    constexpr int timing[]={0,1,2,2,3,3,4,5};
    if(!c.dir || now-c.start>=2*std::size(timing)){
        if(!card(side,second))return -1;
        const float tip=m[12]*32768.f+165.f*m[0]-76.f*m[4]-16.f*m[8];
        c={now,tip>=torso.v[0]*16384.f?1.f:-1.f};
    }
    const int phase=timing[(now-c.start)/2];
    static const bool trace=std::getenv("SS64_TRACE_SANREN")!=nullptr;
    if(trace)fprintf(stderr,"[sweep] %u P%u %d %06X %.0f\n",now,side+1,
        second?2:1,first+phase*normal_fx::stride,c.dir);
    return phase;
}

// Only the supplementary strip gets this transform. Its two front anchors
// are the actual tip and hand pivot of the 130F3C sword in this display list.
constexpr unsigned faces=(normal_fx::Strip::segments/2)*2*normal_fx::Strip::bands;
struct Pose {
    float tip[3],hand[3],tail[3],dir,width;
    void capture(const float* m,unsigned side,int phase){
        const auto& torso=normal_fx::anchors[side];
        dir=cues[side].dir;
        constexpr float thickness[]={27,44,61,64,49,26};
        width=thickness[phase];
        for(int i=0;i<3;++i){
            hand[i]=m[12+i]*32768.f;
            tip[i]=hand[i]+165.f*m[i]-76.f*m[4+i]-16.f*m[8+i];
            tail[i]=torso.v[i]*16384.f;
        }
        tail[0]-=dir*101.f;
        tail[1]-=18.f;
        tail[2]+=175.f;
    }

    void fit(polyVert* vertices) const {
        for(int k=0;k<3;++k){
            auto& v=vertices[k];
            // The forward half of the normal B strip uses V=.18 .. .50.
            const float t=std::clamp((v.texCoords[1]-.18f)/.32f,0.f,1.f);
            const float a=1.f-t, u=v.texCoords[0];
            // A smooth curve from the blade to the trailing end of the
            // thrust. The midpoint follows the grip. Bias the wake toward
            // the near side of the arm so the torso cannot cut it in two.
            const float flare=4.f*t*a;
            const float w=width*flare*(u-.20f);
            // Extend only past the grip. Zero displacement and slope at
            // the join keep the live tip and the forward curve in place.
            const float back=std::max(0.f,t*2.f-1.f);
            const float extra=back*back*(2.f-back);
            for(int i=0;i<3;++i){
                const float control=2.f*hand[i]-.5f*(tip[i]+tail[i]);
                float p=a*a*tip[i]+2.f*t*a*control+t*t*tail[i];
                if(i==0)p+=dir*(w*.68f*a-8.f*flare-105.f*extra);
                if(i==1)p-=w+5.f*flare+9.f*extra;
                if(i==2)p+=flare*(18.f+154.f*t*t);
                v.worldCoords[i]=p/32768.f;
            }
            v.texCoords[0]=u-.40f*std::max(0.f,u-.15f)*(1.f-u);
            v.texCoords[1]=.18f+.82f*t;
        }
    }
};
}
