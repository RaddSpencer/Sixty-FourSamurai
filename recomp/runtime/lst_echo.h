// Bust Galford, Lightning Strike Three (236+AB). Cache the fighter only.
// Each teleport starts a new world-space trail. Scripts are read-only.
#pragma once
#include "pose_echo.h"
namespace lst_echo {
enum Stage { idle, rush, lift, kick, drop };
struct Sequence : pose_echo::Body {
    pose_echo::Pose poses[4];
    Stage stage=idle;
    u32 previous=0,start=0,landing=0;
    int count=0;
    bool sampled=false,capturing=false;
    void enter(Stage next,u32 now){
        for(auto& p:poses){p.frame=0;p.faces.clear();}
        stage=next;start=now;landing=0;count=0;
    }
};
static Sequence side[2];
static bool enabled(){
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64") &&
                         !std::getenv("SS64_NO_LST_ECHO");
    return on;
}
static Stage stage(u32 base){
    if(hw_read8(base+3)!=4 || hw_read8(base+9)!=1)return idle;
    const u16 act=u16(mem_r32(base+0x70));
    const u32 script=mem_r32(base+0x84);
    if(act==0x23){
        // Steps 0 and 1 are the stationary charge and its long pause.
        if(script==0x8026aea4 && hw_read8(base+0x281)==1 &&
           mem_r32(base+0x28c)>=2)return rush;
        // Skip the portrait freeze and the stationary part of the grab.
        if(script==0x8026adfc || script==0x8026ae00 ||
           script==0x8026ae18 || script==0x8026ae24)return lift;
    }
    if(act==0x8297 && (script==0x8026aed8 || script==0x8026aedc))return kick;
    if(act==0x8298 && (script==0x8026aef0 || script==0x8026aef4 ||
                       script==0x8026af08))return drop;
    return idle;
}
static void begin_frame(){
    for(auto& s:side){s.begin();s.sampled=s.capturing=false;}
}
static pose_echo::Body* observe(u32 id,u16 flags,const float* obj){
    if(!(flags&8) || id<0x13119D || id>0x131310 || (id-0x13119D)%7 || !enabled())return nullptr;
    const unsigned player=(flags>>8)&1;
    auto& s=side[player];
    if(id==0x13119D){
        const Stage next=stage(0x8003dbd0u+player*0x2d8);
        if(next==idle)return nullptr;
        if(!s.view.valid)s.view.read();
        if(!s.view.valid)return nullptr;
        s.root=s.view.origin+pose_echo::unrotate(obj+12);
        // Follow the camera even after the last pose has been saved.
        s.sampled=true;
        s.capturing=next!=s.stage || next==rush || s.count<(next==lift ? 2 : 3);
    }
    return s.capturing ? &s : nullptr;
}
static void append(std::vector<HdTri>& frame){
    if(!enabled())return;
    static const bool trace=std::getenv("SS64_TRACE_LST")!=nullptr;
    static constexpr const char* names[]={"idle","rush","lift","kick","drop"};
    const u32 now=hw_frame_number();
    for(int player=0;player<2;++player){
        auto& s=side[player];
        if(!s.sampled && s.stage==idle)continue;
        const u32 base=0x8003dbd0u+player*0x2d8;
        const Stage next=stage(base);
        if(next!=s.stage || now<s.previous || now-s.previous>4)s.enter(next,now);
        s.previous=now;
        if(next==idle || !s.view.valid)continue;
        const bool sample=s.sampled && !s.live.empty();
        s.sampled=false;
        const u32 step=mem_r32(base+0x28c),elapsed=now-s.start;
        auto save=[&](int slot){
            freeze(s.poses[slot],s,now);
            if(trace)fprintf(stderr,"[lst] %u P%d %s %d step=%u height=%.1f faces=%zu\n",
                now,player+1,names[next],slot,step,s.root.v[1]*32768.f,s.poses[slot].faces.size());
        };
        auto draw=[&](int group,const pose_echo::Pose& p,float alpha){
            if(!p.frame || now-p.frame<2 || alpha<=0.f)return;
            const size_t before=frame.size();
            render(frame,p,s.view,p.origin-s.view.origin,u8(21+player*3+group),u8(std::lround(255.f*alpha)));
            if(trace)fprintf(stderr,"[lst-draw] %u P%d %s %u alpha=%.3f tris=%zu\n",
                now,player+1,names[next],p.frame,alpha,frame.size()-before);
        };
        if(next==rush){
            if(sample)save(step%4);
            for(int age=3;age>=1;--age){
                if(step<u32(age))continue;
                const auto& p=s.poses[(step-age)%4];
                if(now-p.frame<=7)draw(3-age,p,.15f*(5-age));
            }
            continue;
        }
        if(next==lift){
            // The turn is tight and overlaps the defender. Keep just two
            // light poses and retire them before the first smoke puff.
            if(sample && s.count<2 && elapsed>=u32(s.count*32))save(s.count++);
            for(int j=0;j<s.count;++j){
                const auto& p=s.poses[j];
                const float fade=std::clamp((48.f-float(now-p.frame))/14.f,0.f,1.f);
                draw(j,p,(j ? .32f : .24f)*fade);
            }
            continue;
        }
        if(next==kick){
            // Wind-up, inversion, then follow-through of the spinning kick.
            constexpr u32 marks[]={4,26,52};
            if(sample && s.count<3 && elapsed>=marks[s.count])save(s.count++);
            for(int j=0;j<s.count;++j){
                const float fade=std::clamp((float(70+13*j)-elapsed)/14.f,0.f,1.f);
                draw(j,s.poses[j],(.35f+.075f*j)*fade);
            }
            continue;
        }
        // The first air frames still contain the ground pose. Wait until
        // the warp is complete, then space samples by actual descent.
        if(mem_r32(base+0x84)==0x8026af08 && !s.landing)s.landing=now;
        if(!s.landing && sample && step>=6 && step<19 && s.count<3 &&
           (!s.count || (s.poses[s.count-1].root.v[1]-s.root.v[1])*32768.f>=195.f))
            save(s.count++);
        for(int j=0;j<s.count;++j){
            const float fade=s.landing ? std::clamp((float(8+4*j)-float(now-s.landing))/8.f,0.f,1.f) : 1.f;
            // Do not tint the live fighter while he hangs near the apex.
            const float distance=(s.poses[j].root.v[1]-s.root.v[1])*32768.f;
            const float reveal=s.landing ? 1.f : std::clamp(distance/90.f,0.f,1.f);
            draw(j,s.poses[j],(.32f+.08f*j)*fade*reveal);
        }
    }
}
} // namespace lst_echo
