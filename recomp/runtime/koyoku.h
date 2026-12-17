// Genjuro's Koyokujin (623+B). Keep the split brush tips, depth and 8-bit UVs.
namespace koyoku_mesh {
using koyoku::count;
using koyoku::first_phase;
constexpr u32 first=0x07B6DA, stride=7;
static_assert(first+(count-1)*stride==0x07B74A);
static u8 select(u32 id,const u32* addr,const u32* sizes,u16 flags) {
    if(id<first || id>=first+count*stride || (id-first)%stride || (flags&0x40))return 0;
    static const bool enabled=!std::strcmp(g_game.rom_folder,"sams64") && !std::getenv("SS64_ORIGINAL_KOYOKU");
    if(!enabled || !sizes[0] || m_texturerom.size()<7*1024*1024)return 0;
    for(int k=0;k<4;++k)for(u32 f=0;f<sizes[k];++f){
        const size_t pos=size_t(addr[k])*3+24*f;
        if(pos+24>m_vertsrom.size())return 0;
        const u16* face=m_vertsrom.data()+pos;
        if(face[0]!=4 || face[1]!=0x8206 || face[2]!=0x4000)return 0;
    }
    return first_phase+(id-first)/stride;
}

static void expand(polyVert& v,u8 phase){
    const auto& p=koyoku::poses[phase-first_phase];
    const float y=v.worldCoords[1]*32768.f-p.y, z=v.worldCoords[2]*32768.f-p.z;
    // One affine transform per pose keeps even the narrow tip triangles intact.
    const float mid=(p.start+p.end)*.5f, ny=std::sin(mid), nz=std::cos(mid);
    const float shift=.20f*(y*ny+z*nz)-.40f*(p.radius-.48f*p.width);
    v.worldCoords[1]=(p.y+1.20f*y+ny*shift)/32768.f;
    v.worldCoords[2]=(p.z+1.20f*z+nz*shift)/32768.f;
    // Use the original page-6 gradient for shade, leaving the two interpolated
    // coordinates free for a smooth per-pixel arc across the irregular triangles.
    const int row=int(v.texCoords[0]*1024.f)&1023, col=int(v.texCoords[1]*1024.f)&1023;
    const int ink=m_texturerom[6*1024*1024+row*1024+col];
    v.light=float(std::clamp(ink-81,0,30))/3.f;
    v.texCoords[0]=(y*ny+z*nz)/p.width;
    v.texCoords[1]=(y*nz-z*ny)/p.width;
}
}
