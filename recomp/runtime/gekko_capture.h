// Included inside video3d.cpp, after the matrix helpers.
namespace gekko_capture {
struct Track {
    u32 frame;
    int index, step;
    bool valid;
};
static Track track[2];

// Each side submits pillars in spawn order. Retire the ones ending in 18
// and carry each survivor's loop counter through the cinematic freeze.
struct Wave {
    Track current[gekko::limit], previous[gekko::limit];
    int count, survivors;
    u32 last;
    int advance(u32 now,int index) {
        if(last!=now){
            survivors=0;
            if(now-last<=120)
                for(int i=0;i<count;++i)
                    if(current[i].index!=18)previous[survivors++]=current[i];
            count=0;last=now;
        }
        if(count>=gekko::limit)return -1;
        int step=index;
        if(index>=11)step+=12;
        else if(index>=7 && count<survivors){
            const Track& p=previous[count];
            int loop=(p.step-p.index)/4;
            if(index<p.index)++loop;
            step+=4*std::min(3,loop);
        }
        current[count++]={now,index,step,true};
        return step;
    }
};
static Wave waves[2];

// Project the lit body joints into the same view as the effect. A soft
// opacity falloff follows each fighter during launch, hit and camera cuts.
static void joint(u16 flags,const float* object){
    float eye[4],clip[4];
    if((m_dl_upload>>10)&1)vecmatmul4(eye,m_cameraMatrix,object+12);
    else std::memcpy(eye,object+12,sizeof eye);
    vecmatmul4(clip,m_projectionMatrix,eye);
    if(clip[3]<=0)return;
    const float x=clip[0]/clip[3]+g_view_offx/256.f;
    const float y=-clip[1]/clip[3]+g_view_offy/256.f;
    auto& r=gekko::pending.fighter[(flags>>8)&1];
    r.l=std::min(r.l,x);r.r=std::max(r.r,x);
    r.t=std::min(r.t,y);r.b=std::max(r.b,y);
}

// The column plays 0..10, repeats 7..10 and then plays 11..18.
// The root spray (19..24) has its own clock. Do not spawn a second emitter.
static u8 observe(u32 id,u16 flags,u16 material,u16 page,const float* object) {
    if(flags&8){joint(flags,object);return 0;}
    if (material!=0x8205 || page!=0x4000 ||
        !effect_alpha::sequence(id,0x5680,25)) return 0;
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64");
    if(!on)return 0;
    const unsigned side=(flags>>8)&1;
    const u32 base=0x8003DBD0u+side*0x2D8;
    if(hw_read8(base+3)!=7)return 0;
    const int index=int((id-0x5680)/7);
    const u16 action=u16(mem_r32(base+0x70));
    const u32 now=hw_frame_number();
    auto& state=track[side];
    const bool recent=state.valid && now-state.frame<=4;
    const bool moon=action==0x855c || action==0x856e;
    const bool lotus=action==0x8568 || action==0x8569 || action==0x856a;
    const bool wave=action==0x8566;
    static const bool singleOn=!std::getenv("SS64_ORIGINAL_GEKKO");
    static const bool extraOn=!std::getenv("SS64_ORIGINAL_WATER_WAVE");
    if(wave || lotus){
        if(!extraOn)return 0;
    }else if(!singleOn || (!moon && !(index>=16 && index<=18 && recent &&
                state.index>=15 && (index==state.index || index==state.index+1)))) {
        state.valid=false;return 0;
    }
    if(index>=19)return u8(side+1);
    auto& group=gekko::pending.side[side];
    if(group.count==gekko::limit){group.overflow=true;return 0;}
    int step=index;
    if(wave){
        step=waves[side].advance(now,index);
        if(step<0){group.overflow=true;return 0;}
        state.valid=false;
    }else{
        if(index>=11 || (index>=7 && recent && (state.step>=11 || index<state.index)))
            step+=4;
        state={now,index,step,true};
    }
    auto& out=group.jets[group.count++];
    out.waveStep=wave?step:-1;
    float mv[16];
    if((m_dl_upload>>10)&1)matmul4(mv,m_cameraMatrix,object);
    else std::memcpy(mv,object,sizeof mv);
    // In the original mesh +Z is horizontal and Y is up. A fully extended
    // shaft is 899/32768 units high. Keep the game's full basis (including
    // the four stock scales), translation, view and projection.
    constexpr float unit=899.f/32768.f;
    float model[16];
    std::memcpy(model,mv,sizeof mv);
    for(int j=0;j<3;j++) {
        const int k=4*(2-j);
        out.eye[j]=-(mv[k]*mv[12]+mv[k+1]*mv[13]+mv[k+2]*mv[14]);
        for(int axis=0;axis<3;axis++)model[4*j+axis]=mv[k+axis]*unit;
    }
    matmul4(out.clip,m_projectionMatrix,model);
    for(int k=0;k<16;k+=4) {
        out.clip[k]+=g_view_offx/256.f*out.clip[k+3];
        out.clip[k+1]-=g_view_offy/256.f*out.clip[k+3];
    }
    // Retain a substantial crest through the repeated attack frames, then
    // accelerate the falling droplets to finish within the native animation.
    constexpr float time[]={.040f,.065f,.094f,.126f,.159f,.192f,.222f,
        .253f,.280f,.304f,.324f,.341f,.358f,.377f,.400f,.438f,.477f,
        .525f,.585f,.655f,.738f,.841f,.970f};
    out.seconds=wave?gekko::waveTime[step]:time[step];
    out.left=g_view_left;out.top=g_view_top;out.right=g_view_right;out.bottom=g_view_bottom;
    static const bool trace=std::getenv("SS64_TRACE_GEKKO")!=nullptr;
    if(trace)fprintf(stderr,"[gekko] %u %u %04X %06X %d %.3f\n",now,side,action,id,step,
        std::sqrt(mv[4]*mv[4]+mv[5]*mv[5]+mv[6]*mv[6]));
    return u8(side+1);
}
}
