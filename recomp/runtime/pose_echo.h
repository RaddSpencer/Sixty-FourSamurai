// Shared HD geometry for frozen fighter poses, with no game state changes.
#pragma once
#include "ss64_camera.h"
namespace pose_echo {
using Point=ss64_camera::Point;
using ss64_camera::unrotate;
struct Face {
    HdTri material{};
    Point position[3], normal;
    bool cull;
};
struct View {
    Point origin{};
    float rotation[16], projection[16], x,y;
    int left,right,top,bottom;
    bool valid=false;
    void read(){
        std::copy_n(m_cameraMatrix,16,rotation);
        std::copy_n(m_projectionMatrix,16,projection);
        x=g_view_offx; y=g_view_offy;
        left=g_view_left; right=g_view_right; top=g_view_top; bottom=g_view_bottom;
        // Latch once with the fighter packets. The same mesh may be displayed twice.
        valid=ss64_camera::read_origin(origin);
    }
};
struct Pose {
    Point root{};
    std::vector<Face> faces;
    Point origin{};
    u32 frame=0;
};
struct Body {
    Point root{};
    View view;
    std::vector<Face> live;
    void begin(){view.valid=false;live.clear();}
};
static void capture(Body& s,const polygon& p,u16 flags,const float* mv){
    s.live.emplace_back();
    auto& f=s.live.back();
    hd_material(f.material,&p);
    float eye[4];
    vecmatmul4(eye,mv,p.faceNormal);
    f.normal=unrotate(eye);
    f.cull=(flags&0x10)!=0;
    for(int k=0;k<3;++k){
        auto& v=p.vert[k];
        vecmatmul4(eye,mv,v.worldCoords);
        f.position[k]=unrotate(eye);
        auto& uv=f.material.v[k];
        uv.s=v.texCoords[0]; uv.t=v.texCoords[1]; uv.light=v.light;
    }
}
static void render(std::vector<HdTri>& frame,const Pose& p,const View& view,
                   Point shift,u8 group,u8 alpha){
    float mv[16];
    std::copy_n(view.rotation,16,mv);
    for(int k=0;k<3;++k)
        mv[12+k]=mv[k]*shift.v[0]+mv[4+k]*shift.v[1]+mv[8+k]*shift.v[2];
    for(auto& face:p.faces){
        if(face.cull){
            float v[3];
            for(int k=0;k<3;k++)v[k]=face.position[0].v[k]+shift.v[k];
            if(vecDotProduct(v,face.normal.v)>=0)continue;
        }
        ClipVert clip[3];
        for(int k=0;k<3;k++){
            const auto& v=face.position[k].v;
            const float pos[]={v[0],v[1],v[2],1.f};
            float eye[4],q[4];
            vecmatmul4(eye,mv,pos);
            vecmatmul4(q,view.projection,eye);
            const auto& uv=face.material.v[k];
            clip[k]={q[0],q[1],q[2],q[3],{uv.s,uv.t,uv.light,0,0}};
        }
        HdVert hd[10];
        const int n=project_hd(hd,clip,3,view.x,view.y);
        if(n<3)continue;
        auto t=face.material;
        t.echo=group; t.echo_alpha=alpha;
        t.clip_l=view.left; t.clip_r=view.right; t.clip_t=view.top; t.clip_b=view.bottom;
        for(int k=1;k<n-1;k++){
            t.v[0]=hd[0]; t.v[1]=hd[k]; t.v[2]=hd[k+1];
            frame.push_back(t);
        }
    }
}
// Oborogatana timing. The oldest fades as the third appears, the middle
// one retires halfway between the first and final deadlines. Zero means
// the last deadline is not known yet (e.g. Tsubame before landing).
static float staggered_alpha(int j,u32 now,u32 firstFadeStart,u32 thirdEnd,float fade){
    constexpr u32 fadeTicks=6;
    const u32 firstEnd=firstFadeStart+fadeTicks-1;
    float alpha=(j?.50f:.35f)*fade;
    if(firstFadeStart && (j==0 || (j==1 && thirdEnd>firstEnd))){
        const u32 end=j==0 ? firstEnd : firstEnd+(thirdEnd-firstEnd+1)/2;
        if(now>=end)return 0.f;
        alpha*=std::min(1.f,float(end-now)/fadeTicks);
    }
    return alpha;
}
static void freeze(Pose& p,Body& s,u32 now){
    p.faces.swap(s.live);
    p.frame=now;
    p.origin=s.view.origin;
    p.root=s.root;
}
} // namespace pose_echo
