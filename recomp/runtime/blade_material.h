// Existing SS64 slashes, with a new material only. No replacement triangles.
namespace blade_mesh {
using sweep145::Vec;
struct Profile {
    u8 phase=0;
    Vec a{},b{};
    std::vector<Vec> inner;
    struct Edge { Vec point; float coord; };
    std::vector<Edge> seams;
    bool checked=false;

    // These meshes reuse tiny, flat-colour texture patches. Recover the
    // width coordinate from their topology without rebuilding any faces.
    bool edges(const std::vector<Vec>& points,const std::vector<int>& ids,bool folded){
        std::map<std::pair<int,int>,int> count;
        std::vector<int> uses(points.size());
        for(size_t i=0;i<ids.size();i+=3){
            for(int j=0;j<3;++j){
                ++uses[ids[i+j]];
                ++count[std::minmax(ids[i+j],ids[i+(j+1)%3])];
            }
        }
        std::vector<std::vector<int>> links(points.size());
        for(const auto& [edge,n]:count)if(n==1){
            auto [x,y]=edge;
            links[x].push_back(y);links[y].push_back(x);
        }
        if(folded){
            // Both faces of Shizukari meet on the bright ridge. The open
            // edges are the two inner lips, except for the shared tips.
            for(size_t i=0;i<points.size();++i)
                if(!links[i].empty() && (points[i]-a).norm() && (points[i]-b).norm())
                    inner.push_back(points[i]);
            return !inner.empty();
        }
        std::vector<int> tips;
        for(size_t i=0;i<points.size();++i){
            if(links[i].size()!=2)return false;
            if(uses[i]==1)tips.push_back(int(i));
        }
        if(tips.size()!=2)return false;
        a=points[tips[0]];b=points[tips[1]];
        // The shorter path between the two tips is the inside of the arc.
        sweep145::Path paths[2];
        for(int i=0;i<2;++i){
            int prev=tips[0],cur=links[prev][i];
            paths[i].add(a);
            while(cur!=tips[1]){
                if(paths[i].points.size()>=points.size())return false;
                paths[i].add(points[cur]);
                int next=links[cur][0]==prev ? links[cur][1] : links[cur][0];
                prev=cur;cur=next;
            }
            paths[i].add(b);
        }
        const auto& shortSide=paths[paths[1].len<paths[0].len].points;
        inner.assign(shortSide.begin()+1,shortSide.end()-1);
        return !inner.empty();
    }

    bool prepare(unsigned index,const u32* addr,const u32* sizes){
        checked=true;
        const u16 material=index>=blade::dew ? 0x9205 : index>=blade::swallow ? 0x9225 :
            blade::thin(index) && (index-blade::snow)%5==1 ? 0x8204 : 0x9206;
        std::vector<Vec> points;
        std::vector<float> coords;
        std::vector<int> ids;
        float span=0;
        for(int k=0;k<4;++k){
            size_t pos=size_t(addr[k])*3;
            for(u32 f=0;f<sizes[k];++f){
                if(pos+3>m_vertsrom.size())return false;
                const auto* face=m_vertsrom.data()+pos;
                // Oboro 0x4802 includes a strip continuation with one new vertex.
                if((face[0]!=4 && face[0]!=14 && face[0]!=0x96) ||
                   face[1]!=material || face[2]!=0x4000)return false;
                if(index>=blade::rising && face[0]!=4)return false;
                const int n=face[0]==0x96 ? 1 : 3;
                pos+=6+n*6;
                if(pos>m_vertsrom.size())return false;
                for(int j=0;j<n;++j){
                    const auto* q=face+3+j*6;
                    Vec v{float(s16(q[0])),float(s16(q[1])),float(s16(q[2]))};
                    const float coord=index>=blade::swallow ? q[4] : q[5];
                    size_t i=0;
                    for(;i<points.size();++i){
                        const float d=(v-points[i]).norm();
                        if(d==0)break;
                        if(d>span){span=d;a=v;b=points[i];}
                    }
                    if(index>=blade::rising)ids.push_back(int(i));
                    if(i==points.size()){
                        points.push_back(v);coords.push_back(coord);
                    }else if(!blade::thin(index) && index<blade::dew && coords[i]!=coord){
                        // At a texture seam the same vertex can be submitted with
                        // different UVs. Resolve it once to keep the rim continuous.
                        coords[i]=std::min(coords[i],coord);
                        auto edge=std::find_if(seams.begin(),seams.end(),[v](const Edge& e){return (v-e.point).norm()==0;});
                        if(edge==seams.end())seams.push_back({v,coords[i]});
                        else edge->coord=coords[i];
                    }
                }
            }
        }
        if(span<1)return false;
        if(index>=blade::rising){
            if(!edges(points,ids,index>=blade::hunt && index<blade::jar))return false;
        }else if(index>=blade::dew){
            // Tsuyuharai pairs its inner lips at approximately (1,-4,9).
            for(Vec v:points)for(Vec w:points){
                const Vec d=v-w;
                if(std::abs(d.x)<=3 && d.y>=-6 && d.y<=-3 && d.z>=8 && d.z<=11){
                    inner.push_back(v);inner.push_back(w);break;
                }
            }
            if(inner.empty())return false;
        }
        phase=u8(index);
        return true;
    }

    void shade(polyVert& v) const {
        const auto* p=v.worldCoords;
        const Vec point{p[0]*32768.f,p[1]*32768.f,p[2]*32768.f};
        const float left=(point-a).norm(),right=(point-b).norm();
        float coord=v.texCoords[phase>=blade::swallow ? 0 : 1]*32768.f;
        for(const auto& e:seams)if((point-e.point).norm()<.5f){coord=e.coord;break;}
        float u=0;
        if(phase>=blade::dew){
            for(Vec w:inner)if((point-w).norm()<.5f){u=1;break;}
        }else if(phase>=blade::swallow){
            u=(coord-17648.f)/1919.f;
            if(phase>=blade::swallow+2)u=1.f-u;
        }else if(blade::thin(phase)){
            u=(phase-blade::snow)%5==1 ? (coord-30350.f)/1768.f : (coord-8208.f)/1953.f;
        }else{
            u=(coord-8270.f)/1827.f;
            const int pose=phase-blade::oboro;
            if((pose>=4 && pose<=9) || pose>=17)u=1.f-u;
        }
        v.texCoords[0]=std::clamp(u,0.f,1.f);
        v.texCoords[1]=left/(left+right);
    }
};
static const Profile* select(u32 id,const u32* addr,const u32* sizes){
    unsigned index;
    if(id>=0x4792 && id<=0x4825 && (id-0x4792)%7==0)index=blade::oboro+(id-0x4792)/7;
    else if(id>=0x486b && id<=0x4913 && (id-0x486b)%7==0)index=blade::snow+(id-0x486b)/7;
    else if(id>=0x7b7ba && id<=0x7b7dd && (id-0x7b7ba)%7==0)index=blade::swallow+(id-0x7b7ba)/7;
    else if(id>=0x7bad1 && id<=0x7baed && (id-0x7bad1)%7==0)index=blade::dew+(id-0x7bad1)/7;
    else if(id>=0x7b5f3 && id<=0x7b69b && (id-0x7b5f3)%7==0)index=blade::rising+(id-0x7b5f3)/7;
    else if(id>=0x7ba6f && id<=0x7baca && (id-0x7ba6f)%7==0)index=blade::hunt+(id-0x7ba6f)/7;
    else if(id>=0x7b8ee && id<=0x7b918 && (id-0x7b8ee)%7==0)index=blade::jar+(id-0x7b8ee)/7;
    else return nullptr;
    static const bool sams=!std::strcmp(g_game.rom_folder,"sams64");
    static const bool four=sams && !std::getenv("SS64_ORIGINAL_FOUR");
    static const bool followups=sams && !std::getenv("SS64_ORIGINAL_FOLLOWUPS");
    if(!(index>=blade::rising ? followups : four))return nullptr;
    static Profile cache[blade::end-blade::oboro];
    auto& p=cache[index-blade::oboro];
    if(!p.checked)p.prepare(index,addr,sizes);
    return p.phase ? &p : nullptr;
}
}
