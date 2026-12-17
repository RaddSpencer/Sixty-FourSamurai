// Two rising sweeps. The original material has longitudinal colour ramps
// on two different rows. Preserve them, including the reversed 12th pose.
namespace kogetsu {
struct Shape {
    float middle,span;        // extended angle range in degrees
    float start,peak,end;     // outer radius at the two tips and midpoint
    float width,texStart;
};
static constexpr Shape poses[]={
    {-38,173,282,304,254,102,621}, {0,170,254,313,242,137,493},
    {46,168,241,329,269,133,624}, {81,131,274,341,281,105,516},
    {103,112,282,345,291,84,640}, {136,119,303,353,309,58,509},
    {-169,130,310,355,303,61,496}, {-114,145,324,351,262,103,624},
    {-65,137,372,434,357,197,488}, {-46,149,351,458,374,232,616},
    {-26,151,338,481,382,278,488}, {8,182,318,486,406,267,610},
    {32,166,344,482,412,235,488}, {55,166,357,478,433,205,621},
    {90,133,371,495,447,153,500}, {113,97,407,514,473,96,493},
    {126,84,418,522,486,67,488}, {132,75,444,522,489,46,493}
};
static void triangle(polyVert* out,unsigned face,unsigned phase) {
    constexpr int bands=normal_fx::Strip::bands,segments=normal_fx::Strip::segments;
    static constexpr int corner[][3]={{0,1,2},{2,1,3}};
    const auto& q=poses[phase-1];
    const float pivot=phase<=8?70.f:118.f;
    for(int i=0;i<3;++i){
        int c=corner[face%2][i];
        float t=float(face/(bands*2)+c/2)/segments;
        float u=float((face/2)%bands+c%2)/bands;
        float h=2.f*t-1.f;
        float angle=(q.middle+h*.5f*q.span)*.01745329252f;
        float far=q.peak+((h<0?q.start:q.end)-q.peak)*h*h;
        float radius=far-q.width*u*(1.f-h*h);
        float x=std::cos(angle)*radius, y=std::sin(angle)*radius+pivot;
        // Lift just the low end of the sweep off the stage during the
        // two grounded passes. The correction is tangent at y=0.
        if(y<0 && (phase==1 || (phase>=7 && phase<=10))){
            float k=phase==1?.00105f:phase==7?.00065f:.00142f;
            y+=k*y*y;
        }
        auto& v=out[i];
        v.worldCoords[0]=x/32768.f;
        v.worldCoords[1]=y/32768.f;
        v.worldCoords[2]=(-.23f*x-.04f*y)/32768.f;
        v.texCoords[0]=(17583.f+1921.f*(phase==12?1.f-u:u))/32768.f;
        v.texCoords[1]=(arc_end(phase)*(1.f-t)+q.texStart*t)/1024.f;
    }
}
}
