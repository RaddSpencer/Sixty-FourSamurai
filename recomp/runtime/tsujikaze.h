// SS64, three sweeps with separate planes. The game's original model
// transforms carry the ribbons through the scene, including mirrored poses.
namespace tsujikaze {
static int select(u32 id,const u32* address,const u32* size) {
    if(id<0x07B862 || id>0x07B8E7 || (id-0x07B862)%7)return -1;
    static const bool enabled=!std::strcmp(g_game.rom_folder,"sams64") &&
                              !std::getenv("SS64_ORIGINAL_WIND");
    if(!enabled || !size[0] || size_t(address[0])*3+3>m_vertsrom.size())return -1;
    const int frame=(id-0x07B862)/7;
    const u16* p=m_vertsrom.data()+size_t(address[0])*3;
    return p[1]==(frame<5?0x93a5:0x9205) && p[2]==0x4000 ? frame : -1;
}
struct V { float x,y,z; };
struct Sweep { V start,outer1,outer2,end,inner1,inner2; };
// Each pair of cubic curves shares both tips. Coordinates are game units
// in the stroke's own basis. Index 9..12 retains the floor splash mesh.
static constexpr Sweep curves[]={
 {{-242,53,295},{-192,-44,289},{-64,-110,221},{74,-72,122},{-179,-8,289},{-52,-60,221}},
 {{-84,13,205},{59,-200,150},{536,-54,-65},{366,257,-165},{82,-89,150},{297,32,-65}},
 {{-2,-76,140},{342,-119,64},{692,321,-189},{150,335,-248},{241,-16,64},{326,237,-189}},
 {{114,-50,86},{460,33,-102},{621,375,-240},{89,338,-279},{279,100,-102},{329,276,-240}},
 {{171,31,-31},{436,93,-125},{555,367,-224},{86,330,-273},{311,146,-125},{319,289,-224}},
 {{-222,-63,16},{-198,76,16},{-168,142,11},{-49,180,5},{-174,45,16},{-126,110,11}},
 {{-195,39,20},{-85,359,23},{456,349,-109},{370,-109,-136},{12,134,23},{237,144,-109}},
 {{-139,98,16},{66,356,4},{436,317,-126},{384,-134,-158},{64,158,4},{197,91,-126}},
 {{50,206,-4},{307,276,-63},{443,78,-151},{421,-126,-161},{211,111,-63},{241,-6,-151}},
 {},{},{},{},
 {{54,-181,-360},{-50,-210,-354},{-140,-192,-227},{-164,-112,-138},{-31,-163,-354},{-108,-161,-227}},
 {{-87,52,-320},{-404,102,-86},{-360,234,178},{-119,192,315},{-243,101,-86},{-222,121,178}},
 {{-209,27,71},{-523,402,346},{469,286,528},{311,-122,75},{-182,54,346},{116,-95,528}},
 {{-221,36,107},{-234,385,490},{565,162,463},{293,-143,-38},{-64,53,490},{205,-104,463}},
 {{-9,125,319},{331,115,280},{491,-143,116},{190,-132,-139},{173,-27,280},{278,-113,116}},
 {{144,-44,150},{324,-37,106},{424,-167,-43},{141,-94,-193},{255,-65,106},{334,-126,-43}},
 {{157,-65,101},{301,-71,66},{369,-167,-70},{148,-89,-195},{260,-91,66},{318,-143,-70}}
};
// Scale about the weapon effect's local origin. Both surface axes
// grow by sqrt(1.25), including on the curved sections of the mesh.
static void triangle(polyVert* out,unsigned face,int frame,bool finisher) {
    constexpr float finishScale=1.118033989f;
    const float scale=finisher ? finishScale : 1.f;
    static constexpr V axes[][3]={
        {{-.536f,.030f,.843f},{-.669f,.590f,-.452f},{.515f,.805f,.294f}},
        {{.94f,-.20f,-.28f},{.27f,.93f,.25f},{-.21f,.31f,-.93f}},
        {{.28f,-.34f,.90f},{.02f,.94f,.34f},{.96f,.07f,-.27f}}
    };
    constexpr int bands=normal_fx::Strip::bands,segments=normal_fx::Strip::segments;
    static constexpr int corner[][3]={{0,1,2},{2,1,3}};
    const auto& s=curves[frame];
    const auto& basis=axes[frame<5?0:frame<13?1:2];
    for(int i=0;i<3;i++){
        const int c=corner[face%2][i];
        const float t=float(face/(2*bands)+c/2)/segments;
        const float u=float((face/2)%bands+c%2)/bands;
        const float r=1.f-t;
        auto bez=[&](float V::*a){
            float p=s.outer1.*a+(s.inner1.*a-s.outer1.*a)*u;
            float q=s.outer2.*a+(s.inner2.*a-s.outer2.*a)*u;
            return r*r*r*(s.start.*a)+3.f*r*t*(r*p+t*q)+t*t*t*(s.end.*a);
        };
        const V v={bez(&V::x),bez(&V::y),bez(&V::z)};
        for(int k=0;k<3;k++){
            const V& b=basis[k];
            out[i].worldCoords[k]=(b.x*v.x+b.y*v.y+b.z*v.z)*scale/32768.f;
        }
        out[i].texCoords[0]=u;
        out[i].texCoords[1]=.12f+.76f*t;
    }
}
// Retain the jagged ground contact. Fade it along the swing instead
// of replacing the tiny fragments with a full-size fourth arc.
static void impact(polyVert* out,int frame) {
    for(int i=0;i<3;i++){
        auto& v=out[i];
        float x=v.worldCoords[0]*32768.f,y=v.worldCoords[1]*32768.f;
        v.worldCoords[0]=(347.f+1.12f*(x-347.f))/32768.f;
        v.worldCoords[1]=(y+.12f*(y+32.f))/32768.f;
        v.texCoords[0]=std::clamp(.14f+(457.f-x)*(frame==9?.004f:.0024f),.12f,.93f);
        v.texCoords[1]=std::clamp(.40f+y*.0026f,.12f,.85f);
    }
}
}
