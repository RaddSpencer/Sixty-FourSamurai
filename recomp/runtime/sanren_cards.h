// Included beside the HNG64 sprite queue. Both card cuts are foreground
// sprites. Their art is rotated, but the cut between rows 42/43 is level.
namespace sanren_cards {
struct Light { float x,y,halfLength,radius,alpha,dir,focus; };
static Light cuts[2][2];
static const SpriteJob* intact[2][2];
static void collect(){
    static const bool on=!std::strcmp(g_game.rom_folder,"sams64") &&
        !std::getenv("SS64_ORIGINAL_TRAILS") && !std::getenv("SS64_NO_SANREN");
    if(!on)return;
    if(!g_settings.enhanced_visual_effects){
        for(auto& side:cuts)for(auto& cut:side)cut={};
        for(auto& side:intact)for(auto& job:side)job=nullptr;
        return;
    }
    for(auto& side:intact)for(auto& job:side)job=nullptr;
    struct Edge {float x=0,y=0,scale=0;};
    Edge half[2][2][2]{};
    for(const auto& j:g_sprite_jobs){
        if(j.group!=0x3000 || j.chainy!=5 || j.chaini)continue;
        const auto* s=&m_spriteram[j.currentsprite*8];
        int move,lower;bool whole=false;
        switch(s[4]&0x7ffff){
        // Start on the first intact card and carry the clock across the
        // palette flashes into the split halves, without firing twice.
        case 0x35a40:case 0x35a04:case 0x359c8:case 0x3598c:
            move=0;lower=1;whole=true;break;
        case 0x37240:case 0x374c8:case 0x37510:case 0x37558:
            move=1;lower=1;whole=true;break;
        case 0x35914:move=0;lower=0;break;
        case 0x35950:move=0;lower=1;break;
        case 0x37048:move=1;lower=0;break;
        case 0x375a0:move=1;lower=1;break;
        default:continue;
        }
        if(j.chainx!=4+move || j.yflip || j.blend==whole)continue;
        const unsigned side=(s[3]>>17)&1;
        const u32 base=0x8003dbd0u+side*0x2d8;
        if(hw_read8(base+3)!=2 || hw_read8(base+9)!=0)continue;
        if(whole)intact[side][move]=&j;
        const float scale=65536.f/j.dx;
        // X cross-sections of the two cuts are [14,58) and [15,71).
        const float mid=move?43.f:36.f;
        half[side][move][lower]={
            j.xpos+(j.xflip?(j.chainx+1)*16-mid:mid)*scale,
            j.ystart+float((43*65536+j.dy-1)/j.dy)-.5f,scale};
    }
    struct Clock {u32 start=0,last=0; Edge intact{};};
    static Clock clocks[2][2];
    const u32 now=hw_frame_number();
    for(unsigned p=0;p<2;++p)for(int k=0;k<2;++k){
        auto& cut=cuts[p][k];cut={};
        const auto& a=half[p][k][0];auto b=half[p][k][1];
        auto& c=clocks[p][k];
        if(b.scale){
            if(!c.last || now-c.last>3)c.start=now;
            else if(now-c.last==3 && c.last-c.start==17)c.start+=2;
            c.last=now;
            c.intact=b;
        }else{
            // At long range both split sprites can have zero position
            // for one pose. Hold the last centre until the pieces arrive.
            if(!c.last || c.last-c.start!=17 || now-c.last>2 || g_sprite_jobs.empty())continue;
            b=c.intact;
        }
        const unsigned age=(now-c.start)/2;
        // Nine intact poses, then keep full reach through separation.
        constexpr int timing[]={0,1,2,3,3,3,3,3,3, 3,3,3,3,3,4,5};
        if(age>=sizeof(timing)/sizeof(timing[0]))continue;
        const int phase=timing[age];
        const auto& stroke=normal_stroke::phases[phase];
        const float dx=a.scale?a.x-b.x:0;
        const float z=std::clamp(b.scale,1.2f,4.4f);
        const float dir=(k?-1.f:1.f)*(p?-1.f:1.f);
        const float center=b.x+.5f*dx;
        cut={center,(a.scale?(a.y+b.y)*.5f:b.y),
            1.20f*((stroke.front-stroke.back)*z*.212f+.34f*std::abs(dx)),
            (.85f+stroke.radius*.132f)*z,arc_opacity(32+phase)*trail_opacity::factor(),dir,.19f+.041f*age};
        static const bool trace=std::getenv("SS64_TRACE_SANREN")!=nullptr;
        if(trace)fprintf(stderr,"[cut] %u P%u %d %u %.1f %.1f %.1f\n",
            now,p+1,k+1,age,cut.x,cut.y,cut.halfLength);
    }
}
// The opaque card covers the middle of the blade. Composite its own
// depth-tested ribbon through the card ink, before the straight glint.
static void show_blade(int y,unsigned side,const SpriteJob& job){
    const int h=g_visarea.max_y-g_visarea.min_y;
    if(!h || y<job.ystart || y>=job.ystart+job.height || !video3d_has_arc() || (fbcontrol(0)&1))return;
    const int row=((y-g_visarea.min_y)*((512<<16)/h))>>16;
    const int scroll=(hw_phys_words(0x30000008)[0]>>21)+256+g_visarea.min_x;
    const int end=std::min(g_visarea.max_x+1,job.xpos+((job.chainx+1)*0x100000+job.dx-1)/job.dx);
    const int bank=(m_tcram[0x4c/4]&0x10000)?0x800:0;
    for(int x=std::max(g_visarea.min_x,job.xpos);x<end;++x){
        const int pos=y*WIDE_W+WIDE_M+x;
        if(m_sprite_zbuffer[pos]!=job.zval || (m_sprite_bitmap[pos]&0xf000)!=0x3000)continue;
        u16 color=0;
        const unsigned alpha=video3d_card_arc((row&511)*512+((x+scroll)&511),side,&color);
        if(!alpha)continue;
        auto& pixel=g_draw[y*g_stride+g_xoff+x];
        pixel=(pixel&0xff000000u)|alpha_blend_r32(pixel,pal_3d[(color&0xf7ff)|bank],alpha*9/10);
    }
}
static void draw(int y){
    for(unsigned p=0;p<2;++p)for(auto* job:intact[p])if(job)show_blade(y,p,*job);
    for(auto& side:cuts)for(const auto& c:side){
        const float dy=std::abs(y-c.y);
        if(c.alpha<=0 || dy>c.radius)continue;
        const int left=std::max(g_visarea.min_x-g_ext,int(c.x-c.halfLength));
        const int right=std::min(g_visarea.max_x+g_ext,int(c.x+c.halfLength));
        u32* dst=&g_draw[y*g_stride+g_xoff];
        for(int x=left;x<=right;++x){
            const float t=.5f+.5f*c.dir*(x-c.x)/c.halfLength;
            const float width=normal_stroke::taper(t);
            if(width<=.001f)continue;
            const float v=dy/(c.radius*width);
            if(v>=1)continue;
            // Narrow hot edge, amber falloff and a much softer outer fringe.
            const float edge=std::max(0.f,1.f-v*7.f);
            const float halo=(1.f-v)*(1.f-v);
            const float flash=std::max(0.f,1.f-std::abs(t-c.focus)*6.f);
            const float a=c.alpha*std::min(1.f,1.85f*width);
            const auto ch=[&](float core,float glow){
                return int(std::min(255.f,a*(core*edge+(glow+52.f*flash)*halo)));
            };
            plot(dst+x,rgb(ch(260,161),ch(246,108),ch(226,34)),2);
        }
    }
}
}
