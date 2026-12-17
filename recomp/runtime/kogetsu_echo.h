// Haohmaru 623+B and the airborne finish of 4632+AB. Only the lit fighter is captured, never the gold arcs.
#pragma once
#include "pose_echo.h"
namespace kogetsu_echo {
struct Sequence : pose_echo::Body {
    pose_echo::Pose poses[3];
    u32 previous=0, stepFrame=0, lastStep=0, targetStep=0;
    u8 phase=0, pending=0;
    bool fresh=false, tenha=false;
    void reset(){
        for(auto& p:poses){p.frame=0;p.faces.clear();}
        previous=stepFrame=lastStep=targetStep=pending=0;
        tenha=false;
    }
};
static Sequence side[2];
static bool enabled(){
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64");
    return on;
}
static void begin_frame(){
    for(auto& s:side){s.begin();s.phase=0;s.fresh=false;}
}
static pose_echo::Body* observe(u32 id,u16 flags){
    if(!enabled())return nullptr;
    const unsigned player=(flags>>8)&1;
    auto& s=side[player];
    // Use the actual mesh index even when the custom blade material is off.
    if(id>=0x03D202 && id<=0x03D279 && (id-0x03D202)%7==0)
        s.phase=1+(id-0x03D202)/7;
    if(!(flags&8) || id<0x130BA0 || id>0x130CB1 || (id-0x130BA0)%7)return nullptr;
    const u32 base=0x8003DBD0u+player*0x2D8;
    const u16 act=u16(mem_r32(base+0x70));
    if(hw_read8(base+3)!=0)return nullptr;
    static const bool kogetsuOn=!std::getenv("SS64_NO_KOGETSU_ECHO");
    static const bool tenhaOn=!std::getenv("SS64_NO_TENHA_ECHO");
    if(act==0x80d5){
        // The whole super shares one action ID. Only its final launch
        // enters jump phase 1 and advances the ascent clock.
        if(!tenhaOn)return nullptr;
        if(!s.tenha){
            if(hw_read8(base+0x281)!=1 || mem_r32(base+0x28c)!=1)return nullptr;
            s.reset();
            s.tenha=true;
        }
    }else{
        if(!kogetsuOn || (act!=0x21 && act!=0x80e1))return nullptr;
        if(s.tenha)s.reset();
        if(act==0x80e1 && !s.poses[0].frame)return nullptr;
    }
    if(!s.view.valid)s.view.read();
    s.fresh=s.view.valid;
    if(!s.fresh || s.poses[2].frame)return nullptr;
    return &s;
}
static u32 apex_step(u32 base){
    // Same jump polynomial as Tsubame. Vertical speed reaches zero at
    // step 1-b/(2a); the normal 623+B reaches this at step 10.
    float a,b;
    u32 bits=mem_r32(base+0x298);
    std::memcpy(&a,&bits,4);
    bits=mem_r32(base+0x29c);
    std::memcpy(&b,&bits,4);
    const float peak=a<0 ? 1.f-b/(2.f*a) : 0.f;
    return peak>=3.f && peak<=30.f ? u32(std::lround(peak)) : 10u;
}
static void append(std::vector<HdTri>& frame){
    if(!enabled())return;
    static const bool traceKogetsu=std::getenv("SS64_TRACE_KOGETSU")!=nullptr;
    static const bool traceTenha=std::getenv("SS64_TRACE_TENHA_ECHO")!=nullptr;
    const u32 now=hw_frame_number();
    for(int player=0;player<2;++player){
        auto& s=side[player];
        if(!s.fresh && !s.poses[0].frame && !s.tenha)continue;
        const u32 base=0x8003DBD0u+player*0x2D8;
        const u16 act=u16(mem_r32(base+0x70));
        if(s.previous && (now<s.previous || now-s.previous>4))s.reset();
        s.previous=now;
        // Tenha uses the last two Kogetsuzan slots, including their fade and opacity.
        const int first=s.tenha ? 1 : 0;
        const char* name=s.tenha ? "tenha-echo" : "kogetsu";
        const bool trace=s.tenha ? traceTenha : traceKogetsu;
        if(hw_read8(base+3)!=0 || (s.tenha ? act!=0x80d5 : (act!=0x21 && act!=0x80e1))){
            if(trace && s.poses[first].frame)fprintf(stderr,"[%s] %u P%d exit %04X\n",name,now,player+1,act);
            s.reset();continue;
        }
        const bool airborne=s.tenha || act==0x80e1;
        const u32 step=airborne ? mem_r32(base+0x28c) : 0;
        const u32 peak=airborne ? apex_step(base) : 0;
        // Retire every pose at zero vertical speed, even if the hit paused the jump.
        if(airborne && step>=peak){
            if(trace && s.poses[first].frame)fprintf(stderr,"[%s] %u P%d apex step=%u\n",name,now,player+1,step);
            s.reset();continue;
        }
        if(step!=s.lastStep){s.lastStep=step;s.stepFrame=now;}
        if(!s.view.valid)continue;
        if(s.fresh){
            s.fresh=false;
            // The attacker's contact pulse precedes the displayed impact
            // by one animation update. 1=hit, 2=guard. Latch once per mesh.
            const u8 contact=s.pending;
            const u8 pulse=hw_read8(base+0x1b5);
            s.pending=(pulse==1 || pulse==2) ? pulse : 0;
            int slot=-1;
            if(s.tenha && !s.poses[1].frame){
                // First airborne pose, then roughly half the rise in world
                // height. Later samples clip against the top of the screen.
                slot=1;
                s.targetStep=std::max(2u,(peak+1)/3);
            }
            // Start at the 54.5 degree upswing, skipping the first impact.
            if(act==0x21 && s.phase==2 && !s.poses[0].frame)slot=0;
            if(airborne && s.poses[0].frame && !s.poses[1].frame &&
               s.phase>=11 && s.phase<=13 && (contact || s.phase==13)){
                slot=1;
                s.targetStep=(step+peak+1)/2;
            }
            if(airborne && s.poses[1].frame && !s.poses[2].frame && step>=s.targetStep)slot=2;
            if(slot>=0 && !s.live.empty()){
                freeze(s.poses[slot],s,now);
                if(trace)fprintf(stderr,"[%s] %u P%d pose%d phase=%u contact=%u step=%u target=%u faces=%zu\n",
                    name,now,player+1,slot+1-first,s.phase,contact,step,s.targetStep,s.poses[slot].faces.size());
            }
        }
        if(!s.poses[first].frame)continue;
        if(now-s.poses[first].frame>120){s.reset();continue;}
        // Two video frames per jump step. Fade in order over the final
        // four steps, tied to actual ascent progress rather than elapsed time.
        constexpr float opacity[]={.40f,.45f,.50f};
        for(int j=first;j<3;++j){
            const auto& p=s.poses[j];
            if(!p.frame || now-p.frame<2)continue;
            float alpha=opacity[j];
            if(airborne){
                const int remaining=2*int(peak-step)-int(now>s.stepFrame)-2*(2-j);
                if(remaining<=0)continue;
                alpha*=std::min(1.f,remaining/4.f);
            }
            const auto before=frame.size();
            render(frame,p,s.view,p.origin-s.view.origin,u8(7+player*4+j),u8(std::lround(alpha*255.f)));
            if(trace)fprintf(stderr,"[%s-draw] %u P%d pose%d alpha=%.3f tris=%zu\n",
                name,now,player+1,j+1-first,alpha,frame.size()-before);
        }
    }
}
}
