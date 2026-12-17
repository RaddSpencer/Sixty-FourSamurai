// Galford (Bust), Lightning Slash 236+B. Only HD fighter meshes are cached.
#pragma once
#include "pose_echo.h"
namespace lightning_echo {
struct Sequence : pose_echo::Body {
    // Current dash sample plus three previous poses. Reuse the storage
    // for the three held poses after the rush has cleared.
    pose_echo::Pose pose[4];
    u32 previous=0,hook=0;
    bool fresh=false,dashing=false;
    void reset(){
        for(auto& p:pose){p.frame=0;p.faces.clear();}
        hook=0;dashing=false;
    }
};
static Sequence side[2];
static bool enabled(){
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64") &&
                         !std::getenv("SS64_NO_LIGHTNING_ECHO");
    return on;
}
static void begin_frame(){
    for(auto& s:side){s.begin();s.fresh=false;}
}
static pose_echo::Body* observe(u32 id,u16 flags,const float* obj){
    if(!(flags&8) || id<0x13119D || id>0x131310 || (id-0x13119D)%7 || !enabled())return nullptr;
    const unsigned player=(flags>>8)&1;
    auto& s=side[player];
    const u32 base=0x8003DBD0u+player*0x2D8;
    const u16 act=u16(mem_r32(base+0x70));
    if(hw_read8(base+3)!=4 || (act!=0x21 && !(s.hook && act==0x829f)))return nullptr;
    if(!s.view.valid)s.view.read();
    if(id==0x13119D && s.view.valid)s.root=s.view.origin+pose_echo::unrotate(obj+12);
    s.fresh=s.view.valid;
    if(!s.fresh || (s.hook && s.pose[2].frame))return nullptr;
    return &s;
}
static float ground_distance(const pose_echo::Point& a,const pose_echo::Point& b){
    const auto d=a-b;
    return 32768.f*std::sqrt(d.v[0]*d.v[0]+d.v[2]*d.v[2]);
}
static void draw(std::vector<HdTri>& frame,Sequence& s,int player,int j,
                 const pose_echo::Pose& p,float opacity,u32 now,bool trace){
    if(!p.frame || now-p.frame<2 || opacity<=0.f)return;
    const auto before=frame.size();
    render(frame,p,s.view,p.origin-s.view.origin,u8(15+player*3+j),u8(std::lround(opacity*255.f)));
    if(trace)fprintf(stderr,"[lightning-draw] %u P%d %s %u alpha=%.3f tris=%zu\n",
        now,player+1,s.hook ? "hold" : "rush",p.frame,opacity,frame.size()-before);
}
static void append(std::vector<HdTri>& frame){
    if(!enabled())return;
    static const bool trace=std::getenv("SS64_TRACE_LIGHTNING")!=nullptr;
    const u32 now=hw_frame_number();
    for(int player=0;player<2;++player){
        auto& s=side[player];
        if(!s.fresh && !s.dashing && !s.hook)continue;
        if(now<s.previous || now-s.previous>4)s.reset();
        s.previous=now;
        const u32 base=0x8003DBD0u+player*0x2D8;
        const u16 act=u16(mem_r32(base+0x70));
        if(hw_read8(base+3)!=4 || (act!=0x21 && !(s.hook && act==0x829f))){
            if(trace && s.hook)fprintf(stderr,"[lightning] %u P%d exit\n",now,player+1);
            s.reset();continue;
        }
        const u32 script=mem_r32(base+0x84);
        const u32 step=mem_r32(base+0x28c);
        const bool sample=s.fresh && !s.live.empty();
        s.fresh=false;
        // The throw and guard branches leave the rush script immediately.
        // A miss returns to a planted pose at step 10 without changing script.
        if(act==0x21 && script==0x8026AF18 && hw_read8(base+0x281)==1 && step<10){
            if(!s.view.valid)continue;
            if(sample){
                if(!s.dashing)s.reset();
                s.dashing=true;
                freeze(s.pose[step%4],s,now);
                if(trace)fprintf(stderr,"[lightning] %u P%d rush step=%u\n",now,player+1,step);
            }
            // Oldest first. Never blend a copy over the current live pose.
            for(int age=3;age>=1;--age){
                if(step<u32(age))continue;
                const auto& p=s.pose[(step-age)%4];
                if(now-p.frame<=7)draw(frame,s,player,3-age,p,.15f*(5-age),now,trace);
            }
            continue;
        }
        if(s.dashing){
            if(trace)fprintf(stderr,"[lightning] %u P%d clear\n",now,player+1);
            s.reset();
        }
        // Script ADFC starts on the same update as cue 200D. It remains
        // active for several frames, so arm only once, even with audio off.
        if(!s.hook && act==0x21 && script==0x8026ADFC && sample)s.hook=now;
        if(!s.hook || !s.view.valid)continue;
        // 46 animation updates from hook to 829F, then 33 through recovery.
        constexpr u32 duration=2*(46+33);
        const u32 end=s.hook+duration;
        if(now>=end){s.reset();continue;}
        if(sample && !s.pose[2].frame){
            // Fit three similar XZ gaps including the final recovery pose.
            // The path bends during the throw. On open ground the gaps are
            // about 199, 197 and 186 units. The lunge advances ~50 units
            // per update, so allow a little slack on its crossing.
            const int j=!s.pose[0].frame ? 0 : !s.pose[1].frame ? 1 : 2;
            const float gap=j ? ground_distance(s.root,s.pose[j-1].root) : 0.f;
            // If a wall shortens the throw, use the slash transition and
            // downswing as deadlines rather than sampling the recovery.
            const bool deadline=act==0x829f && (j==1 || now-s.hook>=108);
            if(!j || gap>=(j==1 ? 197.f : 190.f) || deadline){
                freeze(s.pose[j],s,now);
                if(trace)fprintf(stderr,"[lightning] %u P%d hold%d faces=%zu gap=%.2f\n",
                    now,player+1,j+1,s.pose[j].faces.size(),gap);
            }
        }
        const auto third=s.pose[2].frame;
        const u32 fadeStart=(third && now>=third+2) ? third+2 : 0;
        const float fade=std::min(1.f,float(end-now)/10.f);
        for(int j=0;j<3;++j){
            const float alpha=pose_echo::staggered_alpha(j,now,fadeStart,end,fade);
            draw(frame,s,player,j,s.pose[j],alpha,now,trace);
        }
    }
}
}
