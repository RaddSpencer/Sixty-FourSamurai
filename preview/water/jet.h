// Standalone emitter. All lengths are in units of the nominal jet height.
// Deterministic sampling also works when the game is frozen or rewound.
#pragma once
#include <algorithm>
#include <cmath>
#include <vector>
#include <cstdint>
namespace jet {
using namespace std;
constexpr float tau=6.283185307f;
float sat(float x){return clamp(x,0.f,1.f);}
float ramp(float a,float b,float x){float u=sat((x-a)/(b-a));return u*u*(3-2*u);}
float rnd(unsigned i){
    i+=36867; i^=i>>16; i*=0x7feb352du; i^=i>>15; i*=0x846ca68bu;i^=i>>16;
    return float(i&0xffffff)/16777216.f;
}
struct V {
    float x,y,z;
    V operator+(V b)const{return {x+b.x,y+b.y,z+b.z};}
    V operator-(V b)const{return {x-b.x,y-b.y,z-b.z};}
    V operator*(float b)const{return {x*b,y*b,z*b};}
};
V unit(V p){return p*(1.f/sqrtf(1e-12f+p.x*p.x+p.y*p.y+p.z*p.z));}
V axis(float a){return {cosf(a),0,sinf(a)};}
V cross(V a,V b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
constexpr V up={0,1,0};
struct Vertex {V p,n; float u,v,foam,opacity,kind;};
struct Mesh {
    vector<Vertex> list;
    V right,eye,sky;
    float time,height;
    void quad(Vertex a,Vertex b,Vertex c,Vertex d){
        list.insert(list.end(),{a,b,c,c,d,a});
    }
    // The sample at q was emitted q seconds ago. Flow coordinates stay
    // attached to the moving volume while the silhouette stretches.
    template<bool wave> void stream(int i) {
        float seed=i*17.33f;
        float birth=i==0?.022f:.03f+.095f*rnd(7*i);
        float span=i==0?.37f:.21f+.18f*rnd(i*5+71);
        float h=height*(i==0?.97f:(i<6?.74f+.3f*rnd(i+27):.28f+.42f*rnd(i+31)));
        float travel=.29f+.075f*h+.035f*rnd(i+9);
        float t=time-birth, q0=max(0.f,t-span), q1=min(t,travel);
        if(q1-q0<.0005f)return;
        float w=i==0?.095f:i<6?.042f+.021f*rnd(9*i):.014f+.016f*rnd(i*12);
        float opacity=ramp(.002f,.06f,q1-q0)*(1-ramp(.30f,.525f,t));
        constexpr int N=wave?8:16,M=wave?24:50;
        Vertex row[2][N+1];
        for(int j=0;j<=M;j++){
            float f=float(j)/M,q=q0+(q1-q0)*f,u=q/travel,age=t-q;
            float y=h*(1.54f*u-.54f*u*u);
            float a=i*2.4f+1.13f*u+.48f*sinf(5*u+seed-4*t)+.19f*sin(12*u+seed+3*t);
            float s=i==0?.015f:i<6?.027f+.117f*u:.077f+.136f*u;
            V c=up*y+axis(a)*s+axis(22*u+seed)*(.009f*u);
            c=c+axis(seed+28*age)*(.012f+.009f*u);
            c=c+axis(a+.73f)*(.055f*ramp(.77f,1.f,u));
            float tail=ramp(-.025f,.12f,span-age);
            float cap=sqrtf(max(.0f,1-powf(1-sat(age/.031f),2)));
            cap*=ramp(0,.057f,t);
            float tear=ramp(.16f,.49f,t)*(1-ramp(.0f,.17f,age));
            float r=w*(1.08f-.56f*u+.42f*cosf(10*u+seed+4*t)+.15f*sinf(22*u+seed));
            r=max(r,.23f*w)*tail*cap*(1+.9f*ramp(.55f,.98f,u));
            r*=1-ramp(.18f,.48f,t)*(.48f+.43f*sinf(66*age+seed));
            r*=1+.14f*sinf(91*age+seed);
            r*=ramp(1.01f,.84f,u);
            if(i==0)r*=1-.48f*ramp(.15f,.315f,t)*ramp(.38f,.93f,u);
            r*=1+.12f*ramp(.14f,.0f,y);
            if((j==0 && q0>0)||j==M)r=.0004f;
            auto &cur=row[j&1],&prev=row[1-(j&1)];
            for(int k=0;k<=N;k++){
                float b=tau*k/N;
                float lobe=sinf(b*3+u*8+seed)+.65f*cosf(b*5+20*u+seed);
                V p=c+axis(b)*(r*(1+.185f*lobe));
                p.y+=r*(.23f*lobe+.24f*sinf(b*2-u*14))*ramp(0,.12f,y);
                p.y-=.17f*r*ramp(.06f,.0f,age);
                p.y=max(.002f,p.y);
                float foam=.54f*ramp(.065f,.002f,age)+.18f*tear+.23f*ramp(.73f,1.f,u);
                cur[k]={p,axis(b)+up*(.38f*lobe+.55f*foam),p.x+.61f*p.z+seed,-age*2.4f,foam,opacity*ramp(1.0f,.75f,u),0};
                if(j&&k)quad(prev[k-1],prev[k],cur[k],cur[k-1]);
            }
        }
        // Aerated caps rise with each stream and burst apart at the top.
        for(int k=0;k<(i<6?78:24);k+=wave?6:1){
            unsigned id=25000+i*432+k*5;
            float u=t/travel;
            if(u<=0||u>1.24f)break;
            float rise=h*(1.54f*u-.54f*u*u);
            float a=i*2.4f+1.13f*u+.48f*sinf(5*u+seed-4*t)+.19f*sin(12*u+seed+3*t);
            float s=i==0?.015f:i<6?.027f+.117f*u:.077f+.136f*u;
            V center=up*rise+axis(a)*s+axis(22*u+seed)*(.009f*u)+axis(seed)*(.012f+.009f*u);
            center=center+axis(a+.73f)*(.055f*ramp(.77f,1.f,u));
            V radial=axis(tau*rnd(id));
            float spread=.54f+.89f*rnd(id+1);
            float scatter=ramp(.55f,1.18f,u);
            V pos=center+radial*(w*spread*(.58f+scatter))+up*(w*(rnd(id+2)-.63f)*(1+scatter));
            float size=(.0016f+.009f*powf(rnd(id+3),2))*(1-.5f*scatter);
            float alpha=ramp(.01f,.081f,t)*ramp(1.22f,.72f,u);
            if(pos.y>0)drop(pos,up+radial*.49f,size,alpha,1.16f+.77f*rnd(id+4));
        }
    }
    // Splash skirt with a broken crown, continuously connected to the ground.
    template<bool wave> void crown(int layer){
        float t=time-.015f-layer*.078f;
        if(t<0||t>.61f)return;
        float e=ramp(0,.15f,t)*ramp(.61f,.255f,t);
        constexpr int rings=wave?8:12,sectors=wave?144:240;
        Vertex row[2][sectors+1];
        for(int j=0;j<=rings;j++){
            float v=float(j)/rings;
            auto &cur=row[j&1],&prev=row[1-(j&1)];
            for(int k=0;k<=sectors;k++){
                float a=tau*k/sectors,b=a+layer*4.3f;
                float fold=.48f+.22f*sin(7*b+7*t)+.13f*cos(13*b-14*t)+.11f*sin(19*b+12*t);
                float teeth=fold*fold*.69f+.08f*sin(31*b+7*v-t*23);
                float r=.061f+v*(.079f+.046f*layer+.09f*t+.034f*fold)+.016f*sin(5*b+2*v);
                float h=e*sqrtf(height)*(.061f+.28f*teeth)*(1-layer*.55f);
                r+=.026f*v*sin(9*b+4*v+4*t)+.19f*teeth*v*v*v+.029f*v*v*v;
                float crestY=.002f+h*(v+.44f*v*v-.59f*powf(v,7));
                if constexpr(wave){
                    // Avoid broad, flat sheets across the foreground in groups.
                    crestY=.002f+h*(.43f*v+.36f*v*v-.28f*powf(v,6));
                    r=.055f+.118f*v+.038f*fold*v+.015f*sinf(8*b+4*v+4*t);
                }
                V p=axis(a+.21f*v)*r+up*crestY;
                float foam=ramp(.54f,1.f,v)*(.30f+.49f*fold);
                cur[k]={p,axis(a)+up*(.7f-.9f*v),p.x+.57f*p.z,v*.25f-t*.84f,foam,sqrtf(e)*(.96f-.24f*layer),3};
                if(j==rings && k%2==0){
                    float jitter=rnd(k+layer*87);
                    drop(p+up*(jitter*.057f*e),axis(a)+up*(1-jitter),.001f+.005f*jitter,e,1.65f);
                }
                if(j&&k)quad(prev[k-1],prev[k],cur[k],cur[k-1]);
            }
        }
    }
    void ground(int i){
        float t=time-.11f*i;
        if(t<0||t>.84f)return;
        float e=ramp(0,.07f,t)*ramp(.84f,.32f,t);
        Vertex row[2][121];
        for(int j=0;j<2;j++)for(int k=0;k<=120;k++){
            float a=tau*k/120;
            float r=.05f+.42f*sqrtf(t)+.01f*sinf(a*9+t*8)+.017f*cosf(a*7-t*4);
            float s=j?r:(i==0?.003f:r*.72f);
            auto& z=row[j][k];
            z={axis(a)*s+up*(.001f+i*.003f),up,float(j),a,e,e,2};
            if(j&&k)quad(row[0][k-1],row[0][k],z,row[1][k-1]);
        }
    }
    void drop(V p,V velocity,float radius,float alpha,float stretch){
        V v=unit(velocity-eye*(velocity.x*eye.x+velocity.y*eye.y+velocity.z*eye.z));
        V a=cross(eye,v)*radius,b=v*(radius*stretch);
        quad({p-a-b,eye,-1,-1,0,alpha,1},{p+a-b,eye,1,-1,0,alpha,1},
             {p+a+b,eye,1,1,0,alpha,1},{p-a+b,eye,-1,1,0,alpha,1});
    }
    void spray(int i){
        unsigned s=1000+i*13;
        float a=tau*rnd(s), t=time-.018f-.34f*rnd(s+1);
        if(t<0)return;
        int group=i%5;
        float h=height*(.54f+.47f*rnd(s+2)),v=.14f+.81f*rnd(s+3);
        float gravity=10,vy=sqrtf(2*gravity*h);
        V start=axis(a)*(.03f+.065f*rnd(s+4));
        if(group==0||group==1){vy*=.24f+.39f*rnd(s+5);v*=1.25f;}
        else if(group==2){v*=.56f;}
        else {
            // Fragments peel from the rising strands and carry their momentum.
            float q=.24f*rnd(s+6)+.075f;t-=q;if(t<0)return;
            start=start+up*(h*(2*q/.38f-q*q/.1444f));
            vy=(.38f-q)*6.5f+.62f*rnd(s+7);
        }
        float life=.24f+.34f*rnd(s+8);
        if(group<2)life*=.77f;
        if(t>=life)return;
        V velocity=axis(a)*v+up*(vy-gravity*t);
        V p=start+axis(a)*(v*t)+up*((vy-gravity*t*.5f)*t);
        if(p.y<.006f)return;
        float size=rnd(s+9),r=(.0016f+.007f*size*size*size);
        float alpha=ramp(0,.024f,t)*ramp(life,life*.57f,t);
        drop(p,velocity,r*(.5f+.5f*alpha),alpha,.96f+min(2.6f,abs(velocity.y)*.48f)*rnd(s+10));
    }
    // Bunch fine bubbles into irregular tufts along the advancing front.
    void froth(int i) {
        unsigned s=15000+i*17;
        float a=rnd(s)*tau,t=time-rnd(s+1)*.39f;
        if(t<=0)return;
        float lift=rnd(s+2),v=.7f+1.95f*lift;
        float lifetime=.08f+.16f*rnd(s+3);
        float r=.038f+.087f*rnd(s+5);
        float width=.0012f+.005f*rnd(s+4);
        if(i%3==0){
            t=time-.027f-rnd(s+1)*.163f;
            if(t<=0)return;
            lifetime=.19f+.2f*rnd(s+3);
            v=(2.78f+1.42f*lift)*height;
            width*=1.17f;
        }
        if(t>=lifetime)return;
        float g=i%3==0?6.05f*height:10.f;
        V vel=axis(a)*(.12f+.61f*rnd(s+7))+up*(v-g*t);
        V p=axis(a)*r+vel*t+up*(g*t*t*.5f);
        if(p.y<0)return;
        float alpha=ramp(0,.031f,t)*ramp(lifetime,.54f*lifetime,t);
        drop(p,vel,width*alpha,alpha*.88f,1.1f+1.78f*rnd(s+8));
    }
    template<bool wave=false> void emit(float seconds,float scale,V camera){
        list.clear(); time=seconds;height=scale;eye=unit(camera);
        right=unit(cross(up,eye));sky=cross(eye,right);
        if(seconds<0||seconds>1.25f)return;
        ground(0);ground(1);
        for(int i=0;i<(wave?8:12);i++)stream<wave>(i);
        crown<wave>(0);if constexpr(!wave)crown<false>(1);
        for(int i=0;i<1140;i+=wave?3:1)spray(i);
        for(int i=0;i<1680;i+=wave?4:1)froth(i);
    }
};
}
