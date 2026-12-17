// Oborogatana and Tsubame Gaeshi: freeze just the swordsman's lit body and equipment, without
// copying the opponent, stage, shadow, slash effects or any battle state.
#include "pose_echo.h"
#include "kogetsu_echo.h"
#include "lightning_echo.h"
#include "lst_echo.h"
namespace ukyo {
using pose_echo::Point;
using pose_echo::Pose;
using pose_echo::capture;
using ss64_camera::unrotate;
static constexpr int poseCount=3;
struct Sequence : pose_echo::Body {
    Pose pose[poseCount];
    bool tsubameActive=false;
    u32 landedAt=0;
    u32 launchStep=0, airSteps=0;
    u32 third=0;
    u32 firstFadeStart=0;
    u32 previous=0;
    u32 marker=0;
    void reset(){
        for(auto& p:pose){p.faces.clear();p.frame=0;}
        tsubameActive=false;
        landedAt=0;
        launchStep=airSteps=0;
        third=0;
        firstFadeStart=0;
    }
};
static Sequence side[2];
static bool enabled(){
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64") && !std::getenv("SS64_NO_UKYO");
    return on;
}
static void begin_frame(){
    kogetsu_echo::begin_frame();
    lightning_echo::begin_frame();
    lst_echo::begin_frame();
    for(auto& s:side){s.marker=0; s.begin();}
}
static pose_echo::Body* observe(u32 id,u16 flags,const float* obj){
    if(auto* body=lightning_echo::observe(id,flags,obj))return body;
    if(auto* body=lst_echo::observe(id,flags,obj))return body;
    if(auto* body=kogetsu_echo::observe(id,flags))return body;
    if(!enabled())return nullptr;
    const int player=(flags>>8)&1;
    auto& s=side[player];
    if(id>=0x4792 && id<=0x4825 && (id-0x4792)%7==0)
        s.marker=id;
    if((flags&8) && id>=0x13103F && id<=0x131157){
        if(!s.view.valid)s.view.read();
        if(!s.view.valid)return nullptr;
        if(id==0x13103F)s.root=s.view.origin+unrotate(obj+12);
        // The slash marker comes after the body packets. Keep the unculled
        // geometry available until the whole display list has arrived.
        const u32 offset=player*0x2D8;
        const int action=(hw_read8(0x8003DC42u+offset)<<8)|hw_read8(0x8003DC43u+offset);
        if(action==0x21 && !s.landedAt && (!s.tsubameActive || !s.pose[2].frame))return &s;
        if(action==0x22 || (action==0x8333 && !s.pose[2].frame) ||
           (action==0x8334 && s.pose[1].frame && !s.pose[2].frame && !s.third))return &s;
    }
    return nullptr;
}
// The second slash to the third slash travels about 325 units. Use the
// real turn pose at half travel, independent of facing and hit-stop. On a
// shortened dash use the transition to the final attack before its flash.
static bool mid_dash(const Sequence& s,int action){
    if(!s.pose[1].frame || s.pose[2].frame || s.third || s.marker || s.live.empty())return false;
    if(action==0x8334)return true;
    if(action!=0x8333)return false;
    const Point delta=s.root-s.pose[1].root;
    constexpr float half=162.f/32768.f;
    return delta.v[0]*delta.v[0]+delta.v[2]*delta.v[2]>=half*half;
}
// SS64 advances jump progress in animation steps, not presentation ticks.
// The height curve is a*t*t+b*t. The jump counter includes two setup steps.
// At very low height the flip can take one more step to touch down. The
// actual transition to phase 5 always wins over this sampling estimate.
static int flight_steps(u32 base,u32 step){
    auto read_float=[](u32 addr){
        const u32 bits=mem_r32(addr);
        float v;
        std::memcpy(&v,&bits,sizeof(v));
        return v;
    };
    const float a=read_float(base+0x298), b=read_float(base+0x29c);
    const float flight=a<0 ? -b/a : 0;
    if(!(flight>0 && flight<100) || step>100)return 3;
    int left=int(std::lround(flight))+2-int(step);
    // Empirical one-step corrections for low starts and the transition
    // from the 12-step flip into normal jump recovery.
    if(left<=6 || left==12)++left;
    return std::max(3,left);
}

static void draw_pose(std::vector<HdTri>& frame,const Sequence& s,int player,int j,
                      float opacity,u32 now,bool trace){
    const auto& p=s.pose[j];
    // Vertices are stored relative to the capture camera, in world axes.
    const Point shift=p.origin-s.view.origin;
    const u8 alpha=u8(std::lround(opacity*255.f));
    if(trace){
        fprintf(stderr,"[ukyo-world] %u P%d pose%d shift=%.4f,%.4f,%.4f\n",
                now,player+1,j+1,shift.v[0]*32768,shift.v[1]*32768,shift.v[2]*32768);
        fprintf(stderr,"[ukyo-alpha] %u P%d pose%d %u\n",now,player+1,j+1,unsigned(alpha));
    }
    render(frame,p,s.view,shift,u8(1+player*poseCount+j),alpha);
}
// Both moves retire the oldest echo as the third appears, then the middle
// echo halfway to the planned finish. A zero deadline means not known yet.
static void draw_sequence(std::vector<HdTri>& frame,Sequence& s,int i,u32 now,
                          u32 thirdEnd,float fade,bool trace){
    constexpr u32 delay=2;
    const auto& turn=s.pose[2];
    if(!s.view.valid)return;
    if(turn.frame && now-turn.frame>=delay && !s.firstFadeStart)s.firstFadeStart=now;
    for(int j=0;j<poseCount;++j){
        const auto& p=s.pose[j];
        // SS64 repeats the capture pose on two consecutive video frames.
        if(!p.frame || now-p.frame<delay)continue;
        const float opacity=pose_echo::staggered_alpha(j,now,s.firstFadeStart,thirdEnd,fade);
        if(opacity<=0.f)continue;
        draw_pose(frame,s,i,j,opacity,now,trace);
    }
}
static void tsubame(std::vector<HdTri>& frame,Sequence& s,int player,u32 base,int action,u32 now,bool trace){
    const u8 phase=hw_read8(base+0x281);
    const u32 step=mem_r32(base+0x28c);
    // Freeze sampling on touchdown. The pose lifetime is controlled by the
    // action in append(), not by a fixed number of frames after the jump.
    if(phase==5 || phase==6){
        if(!s.tsubameActive)return;
        if(!s.landedAt){
            s.landedAt=now;
            if(trace)fprintf(stderr,"[tsubame] %u P%d land step=%u phase=%u\n",now,player+1,step,phase);
        }
        // 011E has 12 recovery steps, 0021 has 20. Only use this
        // prediction for pose 2. Pose 3 stays until the actual action exit.
        const u32 recoveryTicks=action==0x11E ? 24u : 40u;
        draw_sequence(frame,s,player,now,s.landedAt+recoveryTicks,1.f,trace);
        return;
    }
    if(phase==0 || phase>6 || step>100 || s.landedAt){
        s.reset();
        return;
    }
    if(!s.view.valid)return;
    if(!s.tsubameActive || step<s.launchStep){
        if(s.live.empty())return;
        s.reset();
        s.tsubameActive=true;
        s.launchStep=step;
        s.airSteps=flight_steps(base,step);
    }
    const u32 age=step-s.launchStep;
    for(int j=0;j<poseCount;++j){
        auto& p=s.pose[j];
        u32 target=(j*s.airSteps+poseCount/2)/poseCount;
        // Leave a distinct airborne pose after the last sample. With four
        // animation steps this selects 0,1,2 instead of an invisible 0,1,3.
        if(j==poseCount-1 && s.airSteps>=4)target=std::min(target,s.airSteps-2);
        if(!p.frame && age>=target && !s.live.empty()){
            freeze(p,s,now);
            if(trace)fprintf(stderr,"[tsubame] %u P%d pose%d step=%u age=%u span=%u faces=%zu\n",
                             now,player+1,j+1,step,age,s.airSteps,p.faces.size());
        }
    }
    draw_sequence(frame,s,player,now,0,1.f,trace);
}
static void append(std::vector<HdTri>& frame){
    kogetsu_echo::append(frame);
    lightning_echo::append(frame);
    lst_echo::append(frame);
    if(!enabled())return;
    static const bool trace=std::getenv("SS64_TRACE_UKYO")!=nullptr;
    const u32 now=hw_frame_number();
    for(int i=0;i<2;++i){
        auto& s=side[i];
        const auto marker=s.marker;
        s.marker=0;
        if(!marker && !s.pose[0].frame && s.live.empty())continue;
        const u32 offset=i*0x2D8;
        const auto ch=hw_read8(0x8003DBD3u+offset);
        const auto action=(hw_read8(0x8003DC42u+offset)<<8)|hw_read8(0x8003DC43u+offset);
        if(trace && marker)fprintf(stderr,"[ukyo] %u P%d char=%02X act=%04X fx=%06X\n",now,i+1,ch,action,marker);
        if(s.previous && (now<s.previous || now-s.previous>4))s.reset();
        s.previous=now;
        // Tsubame either keeps 0021 through recovery or hands off directly
        // to 011E. Ordinary jumping attacks also use 011E; never start there.
        if(ch==3 && (action==0x21 || (s.tsubameActive && action==0x11E))){
            tsubame(frame,s,i,0x8003DBD0u+offset,action,now,trace);
            continue;
        }
        if(s.tsubameActive){
            if(trace)fprintf(stderr,"[tsubame] %u P%d exit action=%04X recovery=%u\n",now,i+1,action,s.landedAt ? now-s.landedAt : 0);
            s.reset();
        }
        if(ch!=3 || (action!=0x22 && action!=0x8333 && action!=0x8334)){
            s.reset();continue;
        }
        if(marker==0x4792 || (action==0x22 && s.pose[1].frame))s.reset();
        // Fourth mesh of each slash, at the high and low extremes.
        int k=marker==0x47A7 ? 0 : marker==0x47D8 ? 1 : mid_dash(s,action) ? 2 : -1;
        if(k>=0 && !s.pose[k].frame && (k==0 || s.pose[0].frame)){
            auto& p=s.pose[k];
            if(!s.live.empty())freeze(p,s,now);
            if(trace)fprintf(stderr,"[ukyo] %u P%d pose%d faces=%zu origin=%.4f,%.4f,%.4f\n",now,i+1,k+1,p.faces.size(),
                p.origin.v[0]*32768,p.origin.v[1]*32768,p.origin.v[2]*32768);
        }
        if(!s.pose[0].frame)continue;
        if(marker==0x47F4 && !s.third)s.third=now;
        constexpr u32 clearTicks=64;
        if(now-s.pose[0].frame>150 || (s.third && now-s.third>=clearTicks)){
            if(trace)fprintf(stderr,"[ukyo] %u P%d clear\n",now,i+1);
            s.reset();continue;
        }
        const float fade=s.third ? std::min(1.f,float(clearTicks-(now-s.third))/10.f) : 1.f;
        draw_sequence(frame,s,i,now,s.third ? s.third+clearTicks : 0,fade,trace);
    }
}
}
