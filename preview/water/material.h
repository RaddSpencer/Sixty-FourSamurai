#pragma once
namespace jet {
constexpr const char* material=R"FX(
cbuffer Jet:register(b0){float4 rightTime, skyAspect, eyeScale, centerHeight;};
struct In { float3 p:POSITION; float3 n:NORMAL; float4 a:TEXCOORD0; float kind:TEXCOORD1; };
struct Vary { float4 p:SV_Position; float3 world:TEXCOORD0; float3 n:TEXCOORD1; float4 a:TEXCOORD2; float kind:TEXCOORD3; };
Vary waterVS(In i){
    Vary o;
    float3 d=i.p-centerHeight.xyz;
    float w=1-dot(d,eyeScale.xyz)*.21;
    o.p=float4(dot(d,rightTime.xyz)*eyeScale.w/skyAspect.w,dot(d,skyAspect.xyz)*eyeScale.w,.5-dot(d,eyeScale.xyz)*.18,w);
    o.world=i.p;o.n=i.n;o.a=i.a;o.kind=i.kind;
    return o;
}
float hash(float2 p){
    float3 q=frac(float3(p.xyx)*float3(.1031,.103,.0973));
    q+=dot(q,q.yzx+33.33);
    return frac((q.x+q.y)*q.z);
}
float noise(float2 p){
    float2 b=floor(p),f=frac(p);
    f=f*f*(3-2*f);
    return lerp(lerp(hash(b),hash(b+float2(1,0)),f.x),lerp(hash(b+float2(0,1)),hash(b+1),f.x),f.y);
}
float fb(float2 p){return noise(p)*.57+noise(p*2.13+17)*.28+noise(p*4.55-4)*.15;}
float4 pm(float3 c,float a){return float4(saturate(c)*a,a);}
float4 waterPS(Vary i, bool front:SV_IsFrontFace):SV_Target{
    float a=i.a.w,t=rightTime.w;
    float2 uv=i.a.xy;
    float3 p=i.world;
    const float3 white=float3(.94,1,1);
    const float3 cyan=float3(.16,.93,1);
    const float3 deep=float3(.018,.14,.59);
    if(i.kind>.5 && i.kind<1.5){
        float r=length(uv);
        float edge=max(.045,fwidth(r)*.63);
        a*=1-smoothstep(1-edge,1+edge,r);clip(a-.02);
        float3 rgb=lerp(float3(.065,.47,.91),cyan,saturate(.63-.54*uv.y+.48*r));
        rgb=lerp(rgb,white,.36*smoothstep(.15,.95,uv.y+.5*r));
        rgb=lerp(rgb,white,saturate(smoothstep(.69,.93,r)*.69+1-smoothstep(.12,.44,length(uv-float2(-.27,.37)))));
        return pm(rgb,a*.93);
    }
    if(i.kind>1.5 && i.kind<2.5){
        float s=uv.x;
        float f=fb(p.xz*31-t);
        float edge=s+.082*(f-.5);
        float foam=smoothstep(.65,.87,edge)*smoothstep(.26,.51,f);
        float gleam=smoothstep(.966,.985,edge);
        float3 rgb=lerp(deep,float3(.05,.63,.95),saturate(.6*f+.53*s));
        rgb=lerp(rgb,white,saturate(foam*.69+gleam));
        return pm(rgb,a*(.07+.28*f+.52*foam+.31*gleam)*smoothstep(0,.11,s));
    }
    float3 n=normalize(i.n);
    float h=max(0,p.y);
    float2 flow=float2(uv.x*29,uv.y*16);
    float2 warp=float2(fb(flow*.68+float2(1,-t*2.3)),noise(flow*1.13+8));
    float2 st=flow+warp*3.25;
    float m=fb(st);
    float micro=noise(st*3.04);
    float vein=1-smoothstep(.01,.075,abs(m-.53));
    float view=abs(dot(n,eyeScale.xyz));
    float rim=pow(1-saturate(view),2.35);
    float glow=saturate(.31+dot(n,float3(-.24,.34,.1))+.8*(m-.48)+.36*rim+.14*h);
    float3 rgb=lerp(float3(.015,.085,.45),float3(.012,.32,.88),smoothstep(.08,.49,glow));
    rgb=lerp(rgb,float3(.015,.78,.96),smoothstep(.42,.68,glow));
    rgb=lerp(rgb,cyan,smoothstep(.65,.84,glow));
    float crest=i.a.z+(.52*m+.32*micro-.41)+.31*rim;
    if(i.kind>2.5){
        float edgeNoise=fb(p.xz*49-t*3+float2(0,p.y*27));
        a*=1-smoothstep(.27,.66,i.a.z-.45*(edgeNoise-.5));
        crest+=.12;
    }
    float spume=smoothstep(.64,.79,crest);
    float gleam=vein*smoothstep(.32,.65,warp.y)+.5*smoothstep(.62,.76,m);
    float glint=.86*smoothstep(.626,.766,m+.19*micro)*smoothstep(.19,.50,glow);
    rgb=lerp(rgb,cyan,saturate(.51*gleam+.59*rim+.5*smoothstep(.36,.66,crest)));
    rgb=lerp(rgb,white,saturate(glint+.58*gleam*rim+.91*spume+.38*rim));
    a*=saturate(.61+.25*m+.19*rim+.33*spume+.14*gleam);
    clip(a-.015);
    return pm(rgb,a);
}
)FX";
}
