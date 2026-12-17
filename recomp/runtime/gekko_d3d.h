// The single jets use the full preview mesh. Both styles of Suichuha share
// an immutable bank of smaller meshes, one per distinct animation sample.
namespace gekko_pass {
static ID3D11VertexShader* vs=nullptr;
static ID3D11PixelShader *ps=nullptr,*wavePS=nullptr,*depthPS=nullptr;
static ID3D11InputLayout* layout=nullptr;
static ID3D11Buffer *vertices=nullptr,*bank=nullptr,*constants[2][gekko::limit]{};
static jet::Mesh mesh;
static bool warmed=false;
static constexpr size_t capacity=120000;
struct Range {UINT first,count;};
static Range baked[gekko::waveSteps]{},single[2]{};
struct Params {
    float rightTime[4], skyAspect[4], eyeScale[4], centerHeight[4], projection[16];
    float fighter[2][4];
};
// Opt-in timing for offline captures. Never wait on the GPU during play.
static ID3D11Query *clockRange=nullptr,*firstStamp=nullptr,*lastStamp=nullptr;
static bool profiling(){
    static const bool enabled=std::getenv("SS64_PROFILE_JETS")!=nullptr;
    if(!enabled)return false;
    if(!clockRange){
        D3D11_QUERY_DESC d{D3D11_QUERY_TIMESTAMP_DISJOINT,0};
        if(FAILED(g_dev->CreateQuery(&d,&clockRange)))return false;
        d.Query=D3D11_QUERY_TIMESTAMP;
        g_dev->CreateQuery(&d,&firstStamp);
        g_dev->CreateQuery(&d,&lastStamp);
    }
    return firstStamp && lastStamp;
}
static void beginProfile(){
    g_ctx->Begin(clockRange);g_ctx->End(firstStamp);
}
static void endProfile(int n,int tris){
    g_ctx->End(lastStamp);g_ctx->End(clockRange);
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT d{};
    UINT64 start=0,end=0;
    g_ctx->Flush();
    for(int retry=0;retry<100;retry++){
        if(g_ctx->GetData(clockRange,&d,sizeof d,0)==S_OK &&
           g_ctx->GetData(firstStamp,&start,sizeof start,0)==S_OK &&
           g_ctx->GetData(lastStamp,&end,sizeof end,0)==S_OK){
            if(!d.Disjoint && d.Frequency && end>=start)
                fprintf(stderr,"[jet-gpu] %u %d %d %dx%d %.4f ms\n",hw_frame_number(),n,tris,
                        g_rt_w,g_rt_h,1000.*double(end-start)/d.Frequency);
            break;
        }
        Sleep(1);
    }
}
static void clear(){
    warmed=false;
    release(clockRange);release(firstStamp);release(lastStamp);
    release(vs);release(ps);release(wavePS);release(depthPS);
    release(layout);release(vertices);release(bank);
    for(auto& row:constants)for(auto& b:row)release(b);
}
static bool makeBank(){
    std::vector<jet::Vertex> data;
    data.reserve(gekko::waveSteps*20000);
    for(int i=0;i<gekko::waveSteps;++i){
        // The game already faces each original panel toward the view.
        mesh.emit<true>(gekko::waveTime[i],1.f,{0,.18f,1});
        if(mesh.list.empty())return false;
        baked[i]={UINT(data.size()),UINT(mesh.list.size())};
        data.insert(data.end(),mesh.list.begin(),mesh.list.end());
    }
    D3D11_BUFFER_DESC d={};
    d.ByteWidth=UINT(data.size()*sizeof(jet::Vertex));
    d.Usage=D3D11_USAGE_IMMUTABLE;d.BindFlags=D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA init={};init.pSysMem=data.data();
    return SUCCEEDED(g_dev->CreateBuffer(&d,&init,&bank));
}
static bool pixel(const char* src,const char* entry,ID3D11PixelShader** shader){
    ID3DBlob* b=compile(src,entry,"ps_5_0");
    if(!b)return false;
    const bool ok=SUCCEEDED(g_dev->CreatePixelShader(b->GetBufferPointer(),b->GetBufferSize(),nullptr,shader));
    release(b);
    return ok;
}
static bool init(){
    const std::string source=std::string(jet::material)+R"(
cbuffer Projection:register(b1){column_major float4x4 mvp:packoffset(c4); float4 body[2]:packoffset(c8);};
Vary gameVS(In i){
    Vary o;
    float4 p=mul(mvp,float4(i.p,1));
    o.p=float4(p.x/skyAspect.w,p.y,(p.z+p.w)*.5,p.w);
    o.world=i.p; o.n=i.n; o.a=i.a; o.kind=i.kind;
    return o;
}
// Keep the scene depth and choose just the nearest water surface. In
// particular, eight stacked columns must not compound to opaque blue.
void depthPS(Vary i){
    if(i.kind>.5 && i.kind<1.5)clip(1-dot(i.a.xy,i.a.xy));
    clip(i.a.w-.05);
}
float protect(float2 screen,float4 bounds){
    float2 d=(screen-bounds.xy)*bounds.zw;
    return 1-smoothstep(.34,1.45,dot(d,d));
}
[earlydepthstencil]
float4 wavePS(Vary i,bool front:SV_IsFrontFace):SV_Target{
    float4 water=waterPS(i,front);
    float keep=max(protect(i.p.xy,body[0]),protect(i.p.xy,body[1]));
    float coverage=lerp(.93,.28,keep);
    water.rgb=min(water.a,water.rgb*float3(1.00,1.11,1.18)+float3(0,.045,.13)*water.a);
    return water*coverage;
}
)";
    ID3DBlob* b=compile(source.c_str(),"gameVS","vs_5_0");
    if(!b)return false;
    const D3D11_INPUT_ELEMENT_DESC fields[]={
        {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"NORMAL",0,DXGI_FORMAT_R32G32B32_FLOAT,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",0,DXGI_FORMAT_R32G32B32A32_FLOAT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
        {"TEXCOORD",1,DXGI_FORMAT_R32_FLOAT,0,40,D3D11_INPUT_PER_VERTEX_DATA,0}};
    static_assert(sizeof(jet::Vertex)==44);
    bool ok=SUCCEEDED(g_dev->CreateVertexShader(b->GetBufferPointer(),b->GetBufferSize(),nullptr,&vs)) &&
            SUCCEEDED(g_dev->CreateInputLayout(fields,4,b->GetBufferPointer(),b->GetBufferSize(),&layout));
    release(b);
    if(!ok)return false;
    if(!pixel(jet::material,"waterPS",&ps))return false;
    D3D11_BUFFER_DESC d={};
    d.Usage=D3D11_USAGE_DYNAMIC;d.CPUAccessFlags=D3D11_CPU_ACCESS_WRITE;
    d.BindFlags=D3D11_BIND_CONSTANT_BUFFER;d.ByteWidth=sizeof(Params);
    for(auto& row:constants)for(auto& cb:row)
        if(FAILED(g_dev->CreateBuffer(&d,nullptr,&cb)))return false;
    d.BindFlags=D3D11_BIND_VERTEX_BUFFER;d.ByteWidth=2*capacity*sizeof(jet::Vertex);
    if(FAILED(g_dev->CreateBuffer(&d,nullptr,&vertices)))return false;
    if(!std::getenv("SS64_ORIGINAL_WATER_WAVE") &&
       !(pixel(source.c_str(),"depthPS",&depthPS) &&
         pixel(source.c_str(),"wavePS",&wavePS) && makeBank()))
        fprintf(stderr,"[hd] wave bank unavailable; retaining native super\n");
    return true;
}
// Ask the driver to prepare the two wave pipelines with the actual MSAA
// target at startup. The normal frame clear immediately follows this pass.
static void warmup(){
    if(warmed || !bank)return;
    Params p{};
    p.projection[0]=p.projection[5]=p.projection[15]=1.f;
    p.skyAspect[3]=1.f;
    p.eyeScale[2]=1.f;
    auto* cb=constants[0][0];
    D3D11_MAPPED_SUBRESOURCE data{};
    if(FAILED(g_ctx->Map(cb,0,D3D11_MAP_WRITE_DISCARD,0,&data)))return;
    std::memcpy(data.pData,&p,sizeof(p));
    g_ctx->Unmap(cb,0);
    const D3D11_VIEWPORT vp={0,0,8,8,0,1};
    const D3D11_RECT rect={0,0,8,8};
    g_ctx->RSSetViewports(1,&vp);
    g_ctx->RSSetScissorRects(1,&rect);
    g_ctx->RSSetState(g_rs);
    g_ctx->OMSetRenderTargets(1,&g_rtv_ms,g_dsv_ms);
    g_ctx->ClearDepthStencilView(g_dsv_ms,D3D11_CLEAR_DEPTH,1,0);
    g_ctx->IASetInputLayout(layout);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    UINT stride=sizeof(jet::Vertex),offset=0;
    g_ctx->IASetVertexBuffers(0,1,&bank,&stride,&offset);
    ID3D11Buffer* buffers[]={cb,cb};
    g_ctx->VSSetConstantBuffers(0,2,buffers);
    g_ctx->PSSetConstantBuffers(0,2,buffers);
    g_ctx->VSSetShader(vs,nullptr,0);
    for(int pass=0;pass<2;pass++){
        g_ctx->OMSetDepthStencilState(pass?g_echo_equal:g_dss_3d,0);
        g_ctx->OMSetBlendState(pass?g_bs_3dblend:g_depth_only,nullptr,0xffffffff);
        g_ctx->PSSetShader(pass?wavePS:depthPS,nullptr,0);
        g_ctx->Draw(baked[8].count,baked[8].first);
    }
    ID3D11Buffer* restore[]={g_cb,nullptr};
    g_ctx->VSSetConstantBuffers(0,2,restore);
    g_ctx->PSSetConstantBuffers(0,2,restore);
    warmed=true;
}
static void bounds(float* out,const gekko::Bounds& r,float wide){
    if(r.l>r.r){out[0]=out[1]=-10;out[2]=out[3]=1;return;}
    out[0]=(.5f+.25f*(r.l+r.r)/wide)*g_rt_w;
    out[1]=(.5f+.25f*(r.b+r.t))*g_rt_h;
    out[2]=wide/(g_rt_w*(.25f*(r.r-r.l)+.065f));
    out[3]=1.f/(g_rt_h*(.25f*(r.b-r.t)+.065f));
}
static unsigned prepare(float wide){
    if(!vertices)return 0;
    D3D11_MAPPED_SUBRESOURCE map{};
    unsigned mask=0;
    for(unsigned i=0;i<2;i++){
        const auto& group=gekko::picture.side[i];
        if(!group.count || group.overflow)continue;
        const bool wave=group.jets[0].waveStep>=0;
        if(wave?!bank:group.count!=1)continue;
        int j=0;
        for(;j<group.count;j++){
            const auto& pose=group.jets[j];
            if((pose.waveStep>=0)!=wave)break;
            const jet::V eye=jet::unit({pose.eye[0],pose.eye[1],pose.eye[2]});
            Params p{};
            p.rightTime[3]=pose.seconds;p.skyAspect[3]=wide;
            p.eyeScale[0]=eye.x;p.eyeScale[1]=eye.y;p.eyeScale[2]=eye.z;
            std::memcpy(p.projection,pose.clip,sizeof(p.projection));
            if(wave){
                for(int k=0;k<2;k++)bounds(p.fighter[k],gekko::picture.fighter[k],wide);
            }else{
                mesh.emit(pose.seconds,1.f,{pose.eye[0],pose.eye[1],pose.eye[2]});
                if(mesh.list.empty() || mesh.list.size()>capacity)break;
                if(!map.pData && FAILED(g_ctx->Map(vertices,0,D3D11_MAP_WRITE_DISCARD,0,&map)))break;
                single[i]={UINT(i*capacity),UINT(mesh.list.size())};
                std::memcpy(static_cast<jet::Vertex*>(map.pData)+single[i].first,mesh.list.data(),mesh.list.size()*sizeof(jet::Vertex));
            }
            D3D11_MAPPED_SUBRESOURCE data{};
            auto* cb=constants[i][j];
            if(FAILED(g_ctx->Map(cb,0,D3D11_MAP_WRITE_DISCARD,0,&data)))break;
            std::memcpy(data.pData,&p,sizeof(p));g_ctx->Unmap(cb,0);
        }
        // Do not hide a side's native artwork unless its entire group is ready.
        if(j==group.count)mask|=1u<<i;
    }
    if(map.pData)g_ctx->Unmap(vertices,0);
    return mask;
}
static void draw(unsigned mask,float x0,float sx,float sy,int width){
    if(!mask)return;
    g_ctx->IASetInputLayout(layout);
    g_ctx->VSSetShader(vs,nullptr,0);
    UINT stride=sizeof(jet::Vertex),offset=0;
    int waves=0,triangles=0;
    for(unsigned i=0;i<2;i++)if((mask&(1u<<i)) && gekko::picture.side[i].jets[0].waveStep>=0)
        waves+=gekko::picture.side[i].count;
    const bool profile=waves && profiling();
    if(profile)beginProfile();
    // One shared visibility pass for all waves, including a mirror match.
    for(int pass=0;pass<(waves?3:1);pass++){
        const bool wave=pass!=0;
        g_ctx->OMSetDepthStencilState(pass==2?g_echo_equal:g_dss_3d,0);
        g_ctx->OMSetBlendState(pass==1?g_depth_only:g_bs_3dblend,nullptr,0xffffffff);
        g_ctx->IASetVertexBuffers(0,1,wave?&bank:&vertices,&stride,&offset);
        g_ctx->PSSetShader(!wave?ps:pass==1?depthPS:wavePS,nullptr,0);
        for(unsigned i=0;i<2;i++)if(mask&(1u<<i)){
            const auto& group=gekko::picture.side[i];
            if((group.jets[0].waveStep>=0)!=wave)continue;
            for(int j=0;j<group.count;j++){
                const auto& p=group.jets[j];
                D3D11_RECT r={(LONG)(x0+p.left*sx),(LONG)(p.top*sy),(LONG)(x0+(p.right+1)*sx),(LONG)((p.bottom+1)*sy)};
                if(p.left<=0 && p.right>=512){r.left=0;r.right=width;}
                g_ctx->RSSetScissorRects(1,&r);
                ID3D11Buffer* cb=constants[i][j];
                ID3D11Buffer* vsBuffers[]={cb,cb};
                g_ctx->VSSetConstantBuffers(0,2,vsBuffers);
                g_ctx->PSSetConstantBuffers(0,2,vsBuffers);
                const auto& range=wave?baked[p.waveStep]:single[i];
                g_ctx->Draw(range.count,range.first);
                if(pass==2)triangles+=range.count/3;
            }
        }
    }
    if(profile)endProfile(waves,triangles);
    ID3D11Buffer* restore[]={g_cb,nullptr};
    g_ctx->VSSetConstantBuffers(0,2,restore);
    g_ctx->PSSetConstantBuffers(0,2,restore);
}
}
