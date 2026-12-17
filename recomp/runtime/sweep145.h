// SS64: this bank shares a material with unrelated effects. Match exact model
// addresses and validate every face before using the normal trail shader.
namespace sweep145 {
constexpr u32 first=0x07ADF7, count=145, step=7;
static_assert(first+(count-1)*step==0x07B1E7);
constexpr int segments=48;
struct Vec {
    float x,y,z;
    Vec operator+(Vec b) const {return {x+b.x,y+b.y,z+b.z};}
    Vec operator-(Vec b) const {return {x-b.x,y-b.y,z-b.z};}
    Vec operator*(float k) const {return {x*k,y*k,z*k};}
    float norm() const {return std::sqrt(x*x+y*y+z*z);}
};
struct Path {
    std::vector<Vec> points;
    std::vector<float> dist;
    float len=0;
    void add(Vec v) {
        if(!points.empty())len+=(v-points.back()).norm();
        points.push_back(v);
        dist.push_back(len);
    }
    Vec sample(float t) const {
        float d=t*len;
        size_t j=1;
        while(j+1<points.size() && dist[j]<d)++j;
        float w=(d-dist[j-1])/(dist[j]-dist[j-1]);
        return points[j-1]+(points[j]-points[j-1])*w;
    }
};
struct Sweep {
    bool checked=false;
    u8 phase=0;
    Vec sides[2][segments+1]{};
    float texStart=0;
    bool build(const u32* addr,const u32* sizes,u8 superPhase=0) {
        const bool super=tenha::active(superPhase);
        std::vector<u16> columns;
        if(!sizes[0] || m_texturerom.size()<6*1024*1024)return false;
        std::vector<Vec> points;
        std::vector<int> uses;
        std::map<std::pair<int,int>,int> edges;
        int votes[7]={};
        for(int k=0;k<4;++k)for(u32 f=0;f<sizes[k];++f){
            const size_t pos=size_t(addr[k])*3+24*f;
            if(pos+24>m_vertsrom.size())return false;
            const auto* face=m_vertsrom.data()+pos;
            if(face[0]!=4 || face[1]!=(super ? 0x9285 : 0x9205) || face[2]!=0x4000)return false;
            int ids[3],s=0,t=0;
            for(int j=0;j<3;++j){
                const auto* v=face+3+j*6;
                s+=v[4]; t+=v[5];
                Vec p{float(s16(v[0])),float(s16(v[1])),float(s16(v[2]))};
                int id=0;
                while(id<int(points.size()) && (points[id]-p).norm()>0)++id;
                if(id==int(points.size())){
                    points.push_back(p);uses.push_back(0);
                    if(super)columns.push_back(v[5]);
                }
                ++uses[id];ids[j]=id;
            }
            for(int j=0;j<3;++j)++edges[std::minmax(ids[j],ids[(j+1)%3])];
            if(super)continue;
            // Original solid patches use palette slots 1..6. Resolve the
            // dominant slot from triangle centres, keeping player palette offsets.
            s/=96;t/=96;
            if(s>=1024 || t>=1024)return false;
            const auto packed=m_texturerom[5*1024*1024+s*512+t/2];
            int color=(packed>>(4*(t&1)))&15;
            if(color>=1 && color<=6)++votes[color];
        }
        int slot=int(std::max_element(votes+1,votes+7)-votes);
        if(!super && !votes[slot])return false;
        std::vector<std::vector<int>> links(points.size());
        for(auto& e:edges)if(e.second==1){
            auto [a,b]=e.first;
            links[a].push_back(b);links[b].push_back(a);
        }
        int a=-1,b=-1;
        float span=0;
        for(int i=0;i<int(points.size());++i){
            if(links[i].size()!=2)return false;
            if(uses[i]!=1)continue;
            for(int j=0;j<i;++j)if(uses[j]==1){
                float d=(points[i]-points[j]).norm();
                if(d>span){span=d;a=j;b=i;}
            }
        }
        if(!span)return false;
        if(super){
            // Start at the low column on both texture ramps regardless of
            // triangle order. Each pose retains its own reach and depth.
            if(columns[a]>columns[b])std::swap(a,b);
            texStart=*std::min_element(columns.begin(),columns.end())/32.f;
            if(std::abs(columns[b]/32.f-arc_end(superPhase))>4.f)return false;
        }
        Path path[2];
        for(int k=0;k<2;++k){
            path[k].add(points[a]);
            int prev=a,cur=links[a][k];
            for(size_t n=0;n<points.size();++n){
                path[k].add(points[cur]);
                if(cur==b)break;
                int next=links[cur][0]==prev?links[cur][1]:links[cur][0];
                prev=cur;cur=next;
            }
            if(cur!=b || path[k].len<1)return false;
        }
        // Walk both edges by arc length in 3D. Keep the outer highlight,
        // add most width inside and let both tips follow the sweep tangent.
        int outer=path[0].len>=path[1].len?0:1;
        for(int j=0;j<=segments;++j){
            float t=float(j)/segments;
            Vec x=path[outer].sample(t),y=path[1-outer].sample(t);
            sides[0][j]=x+(x-y)*.18f;
            sides[1][j]=y+(y-x)*.62f;
        }
        for(auto& side:sides){
            for(int pass=0;pass<4;++pass){
                Vec prev=side[0];
                for(int j=1;j<segments;++j){
                    Vec old=side[j];
                    side[j]=(prev+old*2.f+side[j+1])*.25f;
                    prev=old;
                }
            }
        }
        for(int end:{0,segments}){
            int dir=end? -1:1;
            Vec tip=points[end?b:a];
            Vec tangent=tip-(sides[0][end+dir*6]+sides[1][end+dir*6])*.5f;
            Vec reach=tangent*(.12f*span/std::max(1.f,tangent.norm()));
            for(int j=0;j<segments/2;++j){
                float r=1.f-2.f*j/segments;
                for(auto& side:sides)side[end+j*dir]=side[end+j*dir]+reach*(r*r);
            }
            for(auto& side:sides)side[end]=tip+reach;
        }
        phase=super ? superPhase : u8(31+slot);
        return true;
    }
    // Match Kogetsuzan's nine bands across the width. A single triangle
    // pair per segment makes the narrow highlight zigzag near a tapered tip.
    int bands() const {return tenha::active(phase) ? 9 : 1;}
    int faces() const {return 2*segments*bands();}
    void triangle(polyVert* out,u32 face,u16 flags,float sx,float sy,float sz) const {
        static constexpr int corner[2][3]={{0,1,2},{2,1,3}};
        for(int i=0;i<3;++i){
            const int c=corner[face&1][i], row=face/(2*bands())+c/2;
            const float width=float((face/2)%bands()+c%2)/bands();
            Vec p=sides[c%2][row];
            if(tenha::active(phase))
                p=sides[0][row]+(sides[1][row]-sides[0][row])*width;
            if(flags&0x40)p={p.x*sx/256.f,p.y*sy/256.f,p.z*sz/256.f};
            auto& v=out[i];
            v.worldCoords[0]=p.x/32768.f;
            v.worldCoords[1]=p.y/32768.f;
            v.worldCoords[2]=p.z/32768.f;
            if(tenha::active(phase)){
                float u=arc_reversed(phase) ? 1.f-width : width;
                float t=float(row)/segments;
                v.texCoords[0]=(19631.f+1921.f*u)/32768.f;
                v.texCoords[1]=(texStart*(1.f-t)+arc_end(phase)*t)/1024.f;
            }else{
                v.texCoords[0]=float(c%2);
                v.texCoords[1]=.12f+.76f*row/segments;
            }
        }
    }
};
static const Sweep* select(u32 id,const u32* addr,const u32* sizes) {
    constexpr u32 superFirst=0x07B322;
    static_assert(superFirst+(tenha::count-1)*step==0x07B4C6);
    if(id>=superFirst && id<superFirst+tenha::count*step && !((id-superFirst)%step)){
        static const bool enabled=!std::strcmp(g_game.rom_folder,"sams64") && !std::getenv("SS64_ORIGINAL_TENHA");
        if(!enabled)return nullptr;
        static Sweep cache[tenha::count];
        const unsigned index=(id-superFirst)/step;
        Sweep& s=cache[index];
        if(!s.checked){s.checked=true;s.build(addr,sizes,u8(tenha::first+index));}
        return s.phase?&s:nullptr;
    }
    if(id<first || id>=first+count*step || (id-first)%step)return nullptr;
    static const bool enabled=!std::strcmp(g_game.rom_folder,"sams64") && !std::getenv("SS64_ORIGINAL_145");
    if(!enabled)return nullptr;
    static Sweep cache[count];
    Sweep& s=cache[(id-first)/step];
    if(!s.checked){s.checked=true;if(!s.build(addr,sizes))return nullptr;}
    return s.phase?&s:nullptr;
}
}
