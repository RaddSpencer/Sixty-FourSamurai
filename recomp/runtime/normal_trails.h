// Common SS64 trail library. Each of eight shapes has six 3D blocks.
// Read each mesh once from the installed ROM. The original UVs point to solid
// colour patches, so rebuild continuous coordinates along and across the strip.
#include "normal_stroke.h"
namespace normal_fx {
constexpr unsigned first=0x07B91F, count=48, stride=7;
struct Point { float x,y; };
static Point operator+(Point a,Point b){return {a.x+b.x,a.y+b.y};}
static Point operator-(Point a,Point b){return {a.x-b.x,a.y-b.y};}
static Point operator*(Point a,float s){return {a.x*s,a.y*s};}
static float length(Point a){return std::sqrt(a.x*a.x+a.y*a.y);}
struct Node { Point p{}, out{}; float u=0,t=0; int faces=0; };
// The game submits a fighter's body before its trail. Use the first two
// lit body transforms per palette side, in this display list only. Convert
// them to trail space with the transpose of its orthonormal rotation.
struct Anchor {
    float v[3]{};
    unsigned count=0;
    void add(const float* m) {
        if(count>=2)return;
        for(int i=0;i<3;++i)v[i]+=m[12+i];
        ++count;
    }
    void local(const float* m,float* out) const {
        if(!count)return;
        float r[3]{};
        for(int i=0;i<3;++i)for(int j=0;j<3;++j)
            r[i]+=(v[j]/count-m[12+j])*m[4*i+j]*32768.f;
        if(r[2]>-90 || r[2]<-520 || std::abs(r[0])>270 || std::abs(r[1])>280)return;
        out[0]=r[0]*.68f;out[1]=r[1]*.68f;out[2]=r[2]*.99f;
    }
};
static Anchor anchors[2];
static void clear_anchors(){anchors[0]={};anchors[1]={};}
struct Strip {
    std::vector<Node> nodes;
    static constexpr int segments=48, bands=9;
    std::vector<Node> strip;
    bool checked=false,ok=false;
    int thrust=-1;
    int axis=1;
    int find(Point p) const {
        for (int i=0;i<(int)nodes.size();++i)
            if (nodes[i].p.x==p.x && nodes[i].p.y==p.y) return i;
        return -1;
    }
    bool prepare(int index, const u32* addr,const u32* sizes) {
        checked=true;
        const int group=index/6;
        if(group==1 || group==3)profile=index%6+(group==3?6:0);
        if(group==2)profile=index%6+12;
        axis=group==7?0:1;
        std::map<std::pair<int,int>,int> edges;
        for(int k=0;k<4;++k) for(u32 j=0;j<sizes[k];++j) {
            const size_t pos=size_t(addr[k])*3+j*24;
            if(pos+24>m_vertsrom.size())return false;
            const u16* block=m_vertsrom.data()+pos;
            if(block[0]!=4 || block[1]!=0x93A5 || block[2]!=0x4000)return false;
            int ids[3];
            for(int i=0;i<3;++i) {
                const u16* xyz=block+3+6*i;
                Point p{float(s16(xyz[axis])),float(s16(xyz[2]))};
                int id=find(p);
                if(id<0){id=(int)nodes.size();nodes.push_back({p});}
                ids[i]=id; ++nodes[id].faces;
            }
            for(int i=0;i<3;++i)++edges[std::minmax(ids[i],ids[(i+1)%3])];
        }
        if(nodes.size()<3)return false;
        // Family 7 is a straight thrust. Keep its original direction and
        // palette while replacing the old triangular sheet with a tapered core.
        if(group==6){
            thrust=index%6;
            return true;
        }
        // Narrow multi-pronged shapes use their own longitudinal axis.
        if(group==5){
            Point lo=nodes[0].p,hi=lo;
            for(auto& n:nodes){
                lo.x=std::min(lo.x,n.p.x); hi.x=std::max(hi.x,n.p.x);
                lo.y=std::min(lo.y,n.p.y); hi.y=std::max(hi.y,n.p.y);
            }
            if(hi.x<=lo.x||hi.y<=lo.y)return false;
            for(auto& n:nodes){
                n.u=(n.p.x-lo.x)/(hi.x-lo.x); n.t=(n.p.y-lo.y)/(hi.y-lo.y);
                n.out={(n.p.x-(lo.x+hi.x)*.5f)*1.55f+(lo.x+hi.x)*.5f,n.p.y*1.12f};
            }
            return true;
        }
        std::vector<std::vector<int>> links(nodes.size());
        for(auto& kv:edges)if(kv.second==1){
            auto [a,b]=kv.first; links[a].push_back(b);links[b].push_back(a);
        }
        std::vector<int> ends;
        for(int i=0;i<(int)nodes.size();++i){
            if(links[i].size()!=2)return false;
            if(nodes[i].faces==1)ends.push_back(i);
        }
        if(ends.size()!=2)return false;
        const int a=ends[0], b=ends[1];
        std::vector<int> sides[2];
        float total[2]={};
        for(int k=0;k<2;++k){
            int prev=a,cur=links[a][k]; auto& side=sides[k];side.push_back(a);
            while(side.size()<=nodes.size()){
                total[k]+=length(nodes[cur].p-nodes[prev].p);
                nodes[cur].t=total[k];side.push_back(cur);
                if(cur==b)break;
                int next=links[cur][0]==prev?links[cur][1]:links[cur][0];
                prev=cur;cur=next;
            }
            if(cur!=b||total[k]<1)return false;
            for(int id:side)nodes[id].t/=total[k];
        }
        // Sample the two boundaries in lockstep so the rim cannot zig-zag at
        // diagonals shared by the original, irregularly spaced triangles.
        auto sample=[&](int k,float t){
            const auto& side=sides[k];
            int j=1;
            while(j+1<(int)side.size() && nodes[side[j]].t<t)++j;
            auto vertex=[&](int id){return nodes[side[std::clamp(id,0,(int)side.size()-1)]].p;};
            const Point p=vertex(j-1),q=vertex(j);
            auto tangent=[&](int id){
                Point d=vertex(id+1)-vertex(id-1);
                return d*(length(q-p)/std::max(.001f,length(d)));
            };
            const float begin=nodes[side[j-1]].t, end=nodes[side[j]].t;
            const float u=(t-begin)/std::max(.00001f,end-begin);
            return p+(q-p)*(u*u*(3-2*u))+tangent(j-1)*(u*(1-u)*(1-u))-tangent(j)*(u*u*(1-u));
        };
        int outer=total[0]>=total[1]?0:1;
        const Point center=(nodes[a].p+nodes[b].p)*.5f;
        for(int i=0;i<=segments;++i){
            float t=float(i)/segments;
            Point x=sample(outer,t),y=sample(1-outer,t);
            for(int k=0;k<2;++k){
                Node n;
                n.t=t;n.u=float(k);
                n.out=center+((k?y:x)-center)*1.16f+(k?y-x:x-y)*.26f;
                strip.push_back(n);
            }
        }
        return true;
    }
    // Profiles in the original strip plane (Y,Z). Per shared mesh, independent
    // of player, character and command. Both contours meet at two swept tips.
    // The concave edge must not collapse to a point at the owner's position.
    struct Profile { float y0,z0, yc,zc, y1,z1, recess; };
    static Point crescent(unsigned id, float t, float u, const float* anchor) {
        static constexpr Profile arcs[]={
            {-34,-175, 73,-22,178,-217, 85},
            {-98,-219, 48, -2,194,-234,126},
            {-176,-260,-12,42,204,-234,163},
            {-191,-252,-17,40,169,-215,158},
            {-177,-218,-34,23,113,-177,124},
            {-142,-172,-48, 1, 61,-141, 88},
            {-43,-212,141,-20,284,-304,148},
            {-136,-256,100,20,305,-332,223},
            {-210,-273, 39,68,287,-318,232},
            {-245,-266,  7,69,244,-281,222},
            {-222,-235,-24,28,175,-221,168},
            {-197,-209,-65,-6, 93,-166,122},
            // Shared medium sweeps, including crossed and airborne strokes.
            {-6,-174,113,-34,233,-238,104},
            {-78,-218,79, 2,238,-271,144},
            {-149,-240,36,42,242,-266,180},
            {-188,-251,9,44,196,-241,181},
            {-175,-220,-14,17,144,-197,145},
            {-159,-177,-52,-7,63,-139, 91}
        };
        const Profile& q=arcs[id];
        const float h=t*2.f-1.f, r=std::abs(h);
        const float endY=h<0?q.y0:q.y1;
        const float endZ=h<0?q.z0:q.z1;
        const float depth=id<6?294.f:id<12?280.f:260.f;
        const float reach=anchor[2]<0 ? -anchor[2]/depth : 1.f;
        const float scale=std::clamp(reach,id<6?.75f:.81f,1.10f);
        const float end=q.zc+(endZ-q.zc)*scale;
        const float back=q.zc-q.recess*scale;
        const float along=r+(.33f-.53f*u)*r*(1.f-r*r);
        // Short sweeps can intersect the stage. Scale around the local
        // origin so the low tip and the moving centre rise together.
        const float y=(id<6 || id>=12)
            ? (q.yc+(endY-q.yc)*along)*std::clamp(reach,.67f,1.f)
            : q.yc+(endY-q.yc)*along*std::clamp(scale,.92f,1.f);
        const float outer=q.zc+(end-q.zc)*r*r;
        const float inner=back+(end-back)*r*r*(.5f+.5f*r);
        return {y,outer+(inner-outer)*u};
    }
    int profile=-1;
    void thrust_vertex(polyVert& v,int row,int band,const float* anchor) const {
        const auto& q=normal_stroke::phases[thrust];
        const float reach=anchor[2]<0 ? std::clamp(-anchor[2]/246.f,.79f,1.1f) : 1.f;
        const float t=float(row)/segments, side=2.f*band/bands-1.f;
        const float width=normal_stroke::taper(t);
        const float z=q.back*reach*(1.f-t)+q.front*t;
        v.worldCoords[0]=0;
        v.worldCoords[1]=((1.f-t)*q.offset+side*q.radius*width*reach)/32768.f;
        v.worldCoords[2]=z/32768.f;
        // With an odd band count the middle band straddles the highlight.
        const float edge=std::clamp((std::abs(side)*bands-1.f)/(bands-1),0.f,1.f);
        v.texCoords[0]=.14f+.86f*edge;
        v.texCoords[1]=.9f*t;
    }
    // Keep the outer 24% of the existing mesh fixed. Curve the soft
    // extension gradually toward the fighter instead of making a straight fan.
    bool ribbon() const { return thrust>=0 || !strip.empty(); }
    void triangle(polyVert* out,int face,const float* anchor,int group) const {
        static constexpr int corner[2][3]={{0,1,2},{2,1,3}};
        const Point across=thrust>=0 ? Point{} : strip[strip.size()-2].out-strip[0].out;
        for(int i=0;i<3;++i){
            const int col=corner[face%2][i];
            const int row=(face/(2*bands)+col/2)*2;
            const int band=(face/2)%bands+col%2;
            if(thrust>=0){
                thrust_vertex(out[i],row/2,band,anchor);
                continue;
            }
            const auto& a=strip[row]; const auto& b=strip[row+1];
            if(profile>=0){
                auto& v=out[i];
                const float u=float(band)/bands;
                const Point p=crescent(profile,a.t,u,anchor);
                v.worldCoords[0]=0.f;
                v.worldCoords[1]=p.x/32768.f;
                v.worldCoords[2]=p.y/32768.f;
                v.texCoords[0]=u<=.18f ? u : u-.56f*(u-.18f)*(1.f-u);
                v.texCoords[1]=.18f+.64f*a.t;
                continue;
            }
            const float w=band<=1?0.f:float(band-1)/(bands-1);
            const float u=band==0?0.f:.24f+.76f*w;
            const Point p=a.out+(b.out-a.out)*u;
            auto& v=out[i];
            v.worldCoords[0]=v.worldCoords[1]=0;
            v.worldCoords[axis]=p.x/32768.f; v.worldCoords[2]=p.y/32768.f;
            if(w>0 && anchor[2]<0.f && p.y>anchor[2]){
                const float t=a.t;
                const float curve=4.f*t*(1.f-t);
                const float reach=group<2?.94f:group==4?.70f:.84f;
                const float pull=reach*curve*w*(.48f+.52f*w);
                const float sweep=.105f*curve*(4.f*w*(1.f-w));
                for(int j=0;j<3;++j)
                    v.worldCoords[j]+=(anchor[j]/32768.f-v.worldCoords[j])*pull;
                v.worldCoords[axis]+=across.x*sweep/32768.f;
                v.worldCoords[2]+=across.y*sweep/32768.f;
            }
            v.texCoords[0]=u;v.texCoords[1]=a.t;
        }
    }
    void apply(polyVert& v,const float* anchor) const {
        float* p=v.worldCoords;
        int i=find({p[axis]*32768.f,p[2]*32768.f});
        if(i<0)return;
        const auto& n=nodes[i];
        p[axis]=n.out.x/32768.f; p[2]=n.out.y/32768.f;
        if(anchor[2]<0.f && n.out.y>anchor[2]){
            const float pull=.38f*(1.f-n.t);
            for(int j=0;j<3;++j)p[j]+=(anchor[j]/32768.f-p[j])*pull;
        }
        v.texCoords[0]=n.u;v.texCoords[1]=n.t;
    }
};
static Strip* select(u32 id,const u32* addr,const u32* sizes,u16 flags){
    if(id<first || id>=first+stride*count || (id-first)%stride || (flags&0x40))return nullptr;
    static const bool enabled=!std::strcmp(g_game.rom_folder,"sams64") && !std::getenv("SS64_ORIGINAL_TRAILS");
    static const bool trace=std::getenv("SS64_TRACE_TRAILS")!=nullptr;
    static Strip cache[count];
    const unsigned index=(id-first)/stride;
    Strip& s=cache[index];
    if(!s.checked)s.ok=s.prepare(index,addr,sizes);
    if(trace)fprintf(stderr,"[trail] %u %06X %u %u %u %d\n",hw_frame_number(),id,index/6+1,index%6+1,1+((flags>>8)&1),int(s.ok));
    return enabled&&s.ok?&s:nullptr;
}
}
