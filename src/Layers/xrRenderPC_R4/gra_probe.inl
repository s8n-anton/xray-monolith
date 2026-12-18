#include "../xrRender/FVisual.h"
#include "../../xrEngine/fmesh.h"
#include "../xrRender/FProgressive.h"
#include "../xrRender/FTreeVisual.h"
#include <wrl/client.h>
#include "../../xrEngine/Environment.h"
extern int gra_lens_mode;
extern int gra_lens_res;
extern int gra_lens_trees;
extern int gra_lens_interval;
extern int gra_lens_distance;
extern int gra_lens_lights;

#include <d3dcompiler.h>

// Zero means no complete capture. Both SRVs stay stable across face updates.
float gra_probe_mix = 0.f;
namespace gra_probe {
using Microsoft::WRL::ComPtr;
struct Transform { Fvector4 row[3]; float tree; };
constexpr unsigned maxDraws=420;
struct Params {
    float eye[4], right[4], up[4], front[4], lamps[32][4], colors[32][4], cones[32][4], sunlight[4], toSun[4], hemi[4];
};
static const char program[]=R"HLSL(
cbuffer Probe : register(b0) {
 float4 eye,rt,up,fw,lamps[32],colors[32],cones[32],sunlight,toSun,hemi;
};
struct Out {float4 p:SV_Position; float2 uv:TEXCOORD0; float4 world:TEXCOORD1; float3 n:TEXCOORD3; nointerpolation float tree:TEXCOORD2;};
Out vs(float3 pos:POSITION, float4 normal:NORMAL, int2 tex:TEXCOORD0,
       float4 r0:ROW0,float4 r1:ROW1,float4 r2:ROW2,float isTree:TREE) {
 Out v;
 v.tree=isTree;
 float3 n=normal.zyx*2-1;
 v.n=float3(dot(n,r0.xyz),dot(n,r1.xyz),dot(n,r2.xyz));
 float4 local=float4(pos,1);
 pos=float3(dot(local,r0),dot(local,r1),dot(local,r2));
 float3 d=pos-eye.xyz;
 float z=dot(d,fw.xyz);
 v.p=float4(dot(d,rt.xyz),dot(d,up.xyz), (z-0.09)*fw.w,z);
 v.uv=tex/(isTree>0.5 ? 2048.0 : 1024.0);
 v.world=float4(pos,isTree>0.5 ? 0.82 : (isTree<0 ? max(0.72,normal.a) : normal.a));
 return v;
}
Texture2D base:register(t0);
SamplerState samp:register(s0);
float4 ps(Out v):SV_Target {
 float3 N=v.n*rsqrt(max(dot(v.n,v.n),0.0001));
 float sky=saturate(v.world.w);
 float facing=dot(N,toSun.xyz);
 float diffuse=v.tree>0.5 ? 0.36+0.64*abs(facing) : saturate(facing);
 float3 lighting=0.075+sky*(0.24+1.25*hemi.rgb+1.7*sunlight.rgb*diffuse);
 float3 localLight=0;
 [loop] for(int i=0;i<int(eye.w);i++) {
   float3 l=v.world.xyz-lamps[i].xyz;
   float d2=dot(l,l);
   float norm2=d2*lamps[i].w;
   if(norm2>=1) continue;
   float3 dir=l*rsqrt(max(d2,0.0001));
   float cone=1;
   if(cones[i].w>=0)
      cone=smoothstep(cones[i].w,lerp(cones[i].w,1,0.36),dot(dir,cones[i].xyz));
   float ndl=saturate(-dot(N,dir));
   float att=(1-norm2)*(1-norm2)/(1+6*norm2);
   localLight+=colors[i].rgb*(cone*att*(0.08+0.92*ndl));
 }
 // Soft shoulder retains wall detail and hue even under overlapping lamps.
 float peak=max(localLight.r,max(localLight.g,localLight.b));
 lighting+=localLight*(0.60/(1+0.43*peak));
 float4 albedo=base.SampleLevel(samp,v.uv,v.tree>0.5 ? 1.5 : 3.0);
 if(v.tree>0.5) clip(albedo.a-0.40);
 float3 c=albedo.rgb;
 float3 lit=(c+0.035)*lighting;
 return float4(lit/(1+0.65*lit),1);
}
)HLSL";
struct Item { IRender_Mesh* mesh; dxRender_Visual* visual; UINT transform; CTexture* texture; float key; UINT first, indices; bool colorVertex, terrain; };
struct Probe {
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11Texture2D> staging,current,previous;
    ComPtr<ID3D11RenderTargetView> faces[6];
    ComPtr<ID3D11DepthStencilView> depth;
    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    ComPtr<ID3D11InputLayout> layout, layoutColor;
    ComPtr<ID3D11RasterizerState> raster;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> constants,transforms;
    const UINT sizePx=32u<<gra_lens_res,levels=6u+gra_lens_res;
    u32 skip=0,treeDraws=0;
    int interval=1;
    float distanceLimit=40.f;
    ref_texture a,b;
    xr_vector<Item> meshes, nearby;
    bool valid=false, ready=false;
    u32 face=0, frame=0, draws=0, textured=0;
    Fvector origin{};
    Params params{}, byFace[6]{};
    u32 maxLights=0;
    ~Probe() {
        if(a) a->surface_set(nullptr);
        if(b) b->surface_set(nullptr);
    }
    bool init() {
        auto* d=HW.pDevice;
        if(FAILED(d->CreateDeferredContext(0,&ctx))) return false;
        ComPtr<ID3DBlob> vc,pc,err;
        if(FAILED(D3DCompile(program,sizeof(program)-1,nullptr,nullptr,nullptr,"vs","vs_5_0",0,0,&vc,&err)) ||
           FAILED(D3DCompile(program,sizeof(program)-1,nullptr,nullptr,nullptr,"ps","ps_5_0",0,0,&pc,err.ReleaseAndGetAddressOf()))) {
            if(err) Msg("! [LensCube] %s",(char*)err->GetBufferPointer());
            return false;
        }
        D3D11_INPUT_ELEMENT_DESC elems[]={
          {"POSITION",0,DXGI_FORMAT_R32G32B32_FLOAT,0,0,D3D11_INPUT_PER_VERTEX_DATA,0},
          {"NORMAL",0,DXGI_FORMAT_R8G8B8A8_UNORM,0,12,D3D11_INPUT_PER_VERTEX_DATA,0},
          {"TEXCOORD",0,DXGI_FORMAT_R16G16_SINT,0,24,D3D11_INPUT_PER_VERTEX_DATA,0},
          {"ROW",0,DXGI_FORMAT_R32G32B32A32_FLOAT,1,0,D3D11_INPUT_PER_INSTANCE_DATA,1},
          {"ROW",1,DXGI_FORMAT_R32G32B32A32_FLOAT,1,16,D3D11_INPUT_PER_INSTANCE_DATA,1},
          {"ROW",2,DXGI_FORMAT_R32G32B32A32_FLOAT,1,32,D3D11_INPUT_PER_INSTANCE_DATA,1},
          {"TREE",0,DXGI_FORMAT_R32_FLOAT,1,48,D3D11_INPUT_PER_INSTANCE_DATA,1}};
        if(FAILED(d->CreateVertexShader(vc->GetBufferPointer(),vc->GetBufferSize(),nullptr,&vs)) ||
           FAILED(d->CreateInputLayout(elems,7,vc->GetBufferPointer(),vc->GetBufferSize(),&layout)) ||
           FAILED(d->CreatePixelShader(pc->GetBufferPointer(),pc->GetBufferSize(),nullptr,&ps))) return false;
        elems[2].AlignedByteOffset=28;
        if(FAILED(d->CreateInputLayout(elems,7,vc->GetBufferPointer(),vc->GetBufferSize(),&layoutColor))) return false;
        D3D11_TEXTURE2D_DESC t{};
        t.Width=t.Height=sizePx; t.ArraySize=6; t.MipLevels=levels;
        t.Format=DXGI_FORMAT_R8G8B8A8_UNORM; t.SampleDesc.Count=1;
        t.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        t.MiscFlags=D3D11_RESOURCE_MISC_TEXTURECUBE|D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if(FAILED(d->CreateTexture2D(&t,nullptr,&staging)) || FAILED(d->CreateTexture2D(&t,nullptr,&current)) ||
           FAILED(d->CreateTexture2D(&t,nullptr,&previous))) return false;
        for(UINT i=0;i<6;++i) {
            D3D11_RENDER_TARGET_VIEW_DESC v{};
            v.Format=t.Format; v.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            v.Texture2DArray.FirstArraySlice=i; v.Texture2DArray.ArraySize=1;
            if(FAILED(d->CreateRenderTargetView(staging.Get(),&v,&faces[i]))) return false;
        }
        t.ArraySize=t.MipLevels=1; t.MiscFlags=0; t.Format=DXGI_FORMAT_D24_UNORM_S8_UINT;
        t.BindFlags=D3D11_BIND_DEPTH_STENCIL;
        ComPtr<ID3D11Texture2D> z;
        if(FAILED(d->CreateTexture2D(&t,nullptr,&z)) || FAILED(d->CreateDepthStencilView(z.Get(),nullptr,&depth))) return false;
        D3D11_RASTERIZER_DESC rs{};
        rs.FillMode=D3D11_FILL_SOLID; rs.CullMode=D3D11_CULL_NONE; rs.DepthClipEnable=TRUE;
        D3D11_SAMPLER_DESC ss{};
        ss.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        ss.AddressU=ss.AddressV=ss.AddressW=D3D11_TEXTURE_ADDRESS_WRAP;
        ss.ComparisonFunc=D3D11_COMPARISON_NEVER; ss.MaxLOD=12; ss.MaxAnisotropy=1;
        D3D11_BUFFER_DESC cb{}; cb.ByteWidth=sizeof(Params); cb.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        if(FAILED(d->CreateBuffer(&cb,nullptr,&constants)) || FAILED(d->CreateSamplerState(&ss,&sampler)) ||
           FAILED(d->CreateRasterizerState(&rs,&raster))) return false;
        a.create("$user$gra_lens_now"); b.create("$user$gra_lens_old");
        a->surface_set(current.Get()); b->surface_set(previous.Get());
        if(!a->get_SRView() || !b->get_SRView()) return false;
        static_assert(offsetof(Transform,tree)==48);
        xr_vector<Transform> instances(1);
        instances[0].row[0].set(1,0,0,0); instances[0].row[1].set(0,1,0,0);
        instances[0].row[2].set(0,0,1,0); instances[0].tree=0;
        Transform ground=instances[0]; ground.tree=-1.f;
        instances.push_back(ground);
        for(auto* visual:RImplementation.Visuals) {
            if(!visual) continue;
            const bool tree=visual->Type==MT_TREE_ST || visual->Type==MT_TREE_PM;
            if(!tree && visual->Type!=MT_NORMAL && visual->Type!=MT_PROGRESSIVE) continue;
            IRender_Mesh* m=tree ? static_cast<IRender_Mesh*>(static_cast<FTreeVisual*>(visual))
                                 : static_cast<IRender_Mesh*>(static_cast<Fvisual*>(visual));
            if(!m->rm_geom || !m->rm_geom->dcl || !visual->shader || !m->iCount || !m->p_rm_Vertices || !m->p_rm_Indices) continue;
            auto* e=visual->shader->E[0]._get();
            if(!e || e->flags.bStrictB2F || e->flags.bWmark || e->flags.isWater || e->passes.empty()) continue;
            UINT first=m->iBase, indices=m->iCount;
            if(visual->Type==MT_PROGRESSIVE || visual->Type==MT_TREE_PM) {
                const auto* sw=tree ? static_cast<FTreeVisual_PM*>(visual)->probe_window()
                                    : static_cast<FProgressive*>(visual)->probe_window();
                if(!sw || !sw->num_tris || sw->num_verts>m->vCount || sw->offset>indices ||
                    3u*sw->num_tris>indices-sw->offset) continue;
                first+=sw->offset;
                indices=3u*sw->num_tris;
            }
            bool pos=false,normal=false,uv=false,colorVertex=false;
            for(const auto& el:m->rm_geom->dcl->dcl_code) {
                if(el.Stream || el.UsageIndex) continue;
                pos|=el.Usage==D3DDECLUSAGE_POSITION && !el.Offset && el.Type==D3DDECLTYPE_FLOAT3;
                normal|=el.Usage==D3DDECLUSAGE_NORMAL && el.Offset==12;
                if(el.Usage==D3DDECLUSAGE_TEXCOORD && (el.Type==D3DDECLTYPE_SHORT2 || el.Type==D3DDECLTYPE_SHORT4)) {
                    colorVertex=el.Offset==28;
                    uv=(el.Offset==24 || colorVertex) && m->rm_geom->vb_stride>=UINT(el.Offset)+4;
                }
            }
            if(!pos || !normal || !uv) continue;
            CTexture* tex=nullptr;
            // The first pass can be depth only. Resolve the real base texture by name.
            for(const auto& pass:e->passes) {
                if(!pass || !pass->T || !pass->constants) continue;
                auto* base=pass->constants->get("s_base");
                if(!base || base->destination!=RC_dest_sampler) continue;
                for(const auto& pair:*pass->T) {
                    if(pair.first!=base->samp.index || !pair.second || pair.second->cName.c_str()[0]=='$') continue;
                    tex=pair.second._get(); break;
                }
                if(tex) break;
            }
            const bool terrain=e->flags.isLandscape || e->flags.bLandscape ||
                (tex && strstr(tex->cName.c_str(),"terrain\\"));
            UINT transform=terrain ? 1u : 0u;
            if(tree) {
                if(!tex) continue;
                const auto& mat=static_cast<FTreeVisual*>(visual)->PreparationTransform();
                Transform tr{};
                tr.row[0].set(mat._11,mat._21,mat._31,mat._41);
                tr.row[1].set(mat._12,mat._22,mat._32,mat._42);
                tr.row[2].set(mat._13,mat._23,mat._33,mat._43);
                tr.tree=1;
                transform=UINT(instances.size()); instances.push_back(tr);
            }
            meshes.push_back({m,visual,transform,tex,0.f,first,indices,colorVertex,terrain});
        }
        D3D11_BUFFER_DESC inst{};
        inst.ByteWidth=UINT(sizeof(Transform)*instances.size());
        inst.BindFlags=D3D11_BIND_VERTEX_BUFFER; inst.Usage=D3D11_USAGE_IMMUTABLE;
        D3D11_SUBRESOURCE_DATA data{}; data.pSysMem=instances.data();
        if(FAILED(d->CreateBuffer(&inst,&data,&transforms))) return false;


        return !meshes.empty();
    }
    xr_vector<ISpatial*> probeLights;
    void begin() {
        origin=Device.vCameraPosition;
        params={};
        params.eye[0]=origin.x; params.eye[1]=origin.y; params.eye[2]=origin.z;
        distanceLimit=float(gra_lens_distance);
        interval=gra_lens_interval;
        params.front[3]=distanceLimit/(distanceLimit-0.09f);
        nearby.clear();
        for(auto item:meshes) {
            if(item.transform>1 && !gra_lens_trees) continue;
            const auto& sphere=item.visual->vis.sphere;
            const float distance=origin.distance_to(sphere.P);
            if(distance>sphere.R+distanceLimit || sphere.R<distance*0.016f) continue;
            item.key=distance/(sphere.R+0.1f);
            nearby.push_back(item);
        }
        std::sort(nearby.begin(),nearby.end(),[](const Item& x,const Item& y){if((x.transform>1)!=(y.transform>1)) return x.transform<=1;
            return x.key<y.key;});
        const auto& E=*g_pGamePersistent->Environment().CurrentEnv;
        for(int i=0;i<3;i++) {
            params.sunlight[i]=std::clamp(E.sun_color[i],0.f,3.f);
            params.toSun[i]=-E.sun_dir[i];
            params.hemi[i]=std::clamp(E.hemi_color[i],0.f,1.f);
        }
        // Snapshot all faces together. Never retain light pointers across frames.
        Fvector extent; extent.set(distanceLimit,distanceLimit,distanceLimit);
        probeLights.clear();
        g_SpatialSpace->q_box(probeLights,0,STYPE_LIGHTSOURCE,origin,extent);
        maxLights=0;
        for(int side=0;side<6;++side) {
            selectLights(side);
            byFace[side]=params;
        }
        draws=textured=terrainDraws=treeDraws=0;
    }
    void selectLights(int side) {
        // Keep one spare score. A source at the budget boundary contributes zero
        // from either side, even when two lights exchange rank.
        struct Candidate { light* lamp; float score, fade; };
        Candidate best[33]{};
        int used=0;
        for(auto* spatial:probeLights) {
            auto* l=static_cast<light*>(spatial->dcast_Light());
            if(!l || !l->flags.bActive || l->flags.bHudMode || l->range<0.2f || l->range>60.f) continue;
            if(l->flags.type!=IRender_Light::POINT && l->flags.type!=IRender_Light::SPOT) continue;
            Fvector delta; delta.sub(l->position,origin);
            const int axis=side/2;
            const float z=delta[axis]*(side%2 ? -1.f : 1.f);
            const float edge=std::max(fabsf(delta[(axis+1)%3]),fabsf(delta[(axis+2)%3]));
            if(z < -l->range || edge>z+1.415f*l->range) continue;
            const float d2=delta.square_magnitude();
            if(!gra_lens_lights || d2>=distanceLimit*distanceLimit) continue;
            const float t=std::clamp((distanceLimit-sqrtf(d2))/(distanceLimit*0.22f),0.f,1.f);
            const float fade=t*t*(3.f-2.f*t);
            const float intensity=l->color.r+l->color.g+l->color.b;
            const float reach=std::clamp(l->range,1.f,12.f);
            const float score=fade*(intensity/(1.f+intensity))*(0.5f+reach*0.1f)/(8.f+sqrtf(d2));
            if(score<=0.f || (used==33 && score<=best[32].score)) continue;
            int k=used<33 ? used++ : 32;
            while(k>0 && best[k-1].score<score) { best[k]=best[k-1]; --k; }
            best[k]={l,score,fade};
        }
        const float cutoff=best[gra_lens_lights].score;
        const int count=used<gra_lens_lights ? used : gra_lens_lights;
        params.eye[3]=float(count);
        maxLights=std::max(maxLights,u32(count));
        for(int k=0;k<count;++k) {
            const auto* l=best[k].lamp;
            const float t=std::clamp(3.f*(best[k].score-cutoff)/best[k].score,0.f,1.f);
            const float f=best[k].fade*t*t*(3.f-2.f*t);
            auto& p=params.lamps[k]; auto& c=params.colors[k];
            p[0]=l->position.x; p[1]=l->position.y; p[2]=l->position.z; p[3]=1.f/(l->range*l->range);
            auto& cone=params.cones[k];
            cone[0]=l->direction.x; cone[1]=l->direction.y; cone[2]=l->direction.z;
            cone[3]=l->flags.type==IRender_Light::SPOT ? std::clamp(cosf(l->cone*0.5f),0.f,0.9999f) : -1.f;
            c[0]=l->color.r*f; c[1]=l->color.g*f; c[2]=l->color.b*f;
        }
    }
    void render() {
        // Do not flash the sky after lowering the scope at the same spot.
        if(frame+1!=Device.dwFrame) {
            face=skip=0;
            if(origin.distance_to_sqr(Device.vCameraPosition)>2.25f) ready=false;
        }
        if(origin.distance_to_sqr(Device.vCameraPosition)>36.f) { ready=false; face=skip=0; }
        frame=Device.dwFrame;
        // Blend every rendered frame, even when a face is captured less often.
        if(skip) {
            --skip;
            gra_probe_mix=ready ? (face*interval+interval-skip)/(6.f*interval) : 0.f;
            return;
        }
        if(!face) begin();
        skip=interval-1;
        static constexpr float axes[6][3][3]={
          {{0,0,-1},{0,1,0},{1,0,0}},{{0,0,1},{0,1,0},{-1,0,0}},
          {{1,0,0},{0,0,-1},{0,1,0}},{{1,0,0},{0,0,1},{0,-1,0}},
          {{1,0,0},{0,1,0},{0,0,1}},{{-1,0,0},{0,1,0},{0,0,-1}}};
        params=byFace[face];
        const auto& basis=axes[face];
        memcpy(params.right,basis[0],12); memcpy(params.up,basis[1],12); memcpy(params.front,basis[2],12);
        ctx->UpdateSubresource(constants.Get(),0,nullptr,&params,0,0);
        ctx->VSSetConstantBuffers(0,1,constants.GetAddressOf());
        ctx->PSSetConstantBuffers(0,1,constants.GetAddressOf());
        ctx->VSSetShader(vs.Get(),nullptr,0); ctx->PSSetShader(ps.Get(),nullptr,0);
        ctx->PSSetSamplers(0,1,sampler.GetAddressOf());
        ID3D11InputLayout* activeLayout=nullptr;
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->RSSetState(raster.Get());
        const D3D11_VIEWPORT vp={0,0,float(sizePx),float(sizePx),0,1};
        ctx->RSSetViewports(1,&vp);
        const float clear[]={0,0,0,0};
        ctx->ClearRenderTargetView(faces[face].Get(),clear);
        ctx->ClearDepthStencilView(depth.Get(),D3D11_CLEAR_DEPTH,1.f,0);
        ctx->OMSetRenderTargets(1,faces[face].GetAddressOf(),depth.Get());
        const UINT instanceStride=sizeof(Transform),instanceOffset=0;
        ctx->IASetVertexBuffers(1,1,transforms.GetAddressOf(),&instanceStride,&instanceOffset);
        unsigned count=0;
        for(const auto& item:nearby) {
            auto* m=item.mesh;
            const auto& sphere=item.visual->vis.sphere;
            Fvector delta; delta.sub(sphere.P,origin);
            auto proj=[&](int i){return delta.x*basis[i][0]+delta.y*basis[i][1]+delta.z*basis[i][2];};
            float z=proj(2);
            if(z < -sphere.R || fabsf(proj(0))>z+1.415f*sphere.R || fabsf(proj(1))>z+1.415f*sphere.R) continue;
            ID3D11ShaderResourceView* srv=nullptr;
            auto* t=item.texture;
            if(t && t->flags.bLoaded && !t->flags.bUser && !t->flags.bLoadedAsStaging)
                srv=t->get_SRView();
            if(item.transform>1 && !srv) continue;
            if(srv) ++textured;
            ctx->PSSetShaderResources(0,1,&srv);
            const UINT stride=m->rm_geom->vb_stride,offset=0;
            ctx->IASetVertexBuffers(0,1,&m->p_rm_Vertices,&stride,&offset);
            ctx->IASetIndexBuffer(m->p_rm_Indices,DXGI_FORMAT_R16_UINT,0);
            auto* input=item.colorVertex ? layoutColor.Get() : layout.Get();
            if(input!=activeLayout) { ctx->IASetInputLayout(input); activeLayout=input; }
            ctx->DrawIndexedInstanced(item.indices,1,item.first,m->vBase,item.transform);
            if(item.transform>1) ++treeDraws;
            if(item.terrain) ++terrainDraws;
            if(++count>=maxDraws) break;
        }
        draws+=count;
        ComPtr<ID3D11CommandList> list;
        if(FAILED(ctx->FinishCommandList(FALSE,&list))) {
            Msg("! [LensCube] command list failed"); valid=false; gra_probe_mix=0.f; return;
        }
        HW.pContext->ExecuteCommandList(list.Get(),TRUE);
        if(++face==6) {
            face=0;
            if(ready) HW.pContext->CopyResource(previous.Get(),current.Get());
            for(UINT i=0;i<6;i++) HW.pContext->CopySubresourceRegion(current.Get(),i*levels,0,0,0,staging.Get(),i*levels,nullptr);
            HW.pContext->GenerateMips(a->get_SRView());
            if(!ready) {
                HW.pContext->CopyResource(previous.Get(),current.Get());
            }
            ready=true;
        }
        gra_probe_mix=ready ? (face*interval+1.f)/(6.f*interval) : 0.f;
    }
    u32 terrainDraws=0;
};
static std::unique_ptr<Probe> probe;
static bool checked=false,enabled=false;
}
void gra_probe_reset() {
    gra_probe::probe.reset();
    gra_probe::checked=false;
    gra_probe_mix=0.f;
}
static void gra_probe_update(bool lens) {
    using namespace gra_probe;
    gra_probe_mix=0.f;
    if(probe && (gra_lens_mode!=2 || probe->sizePx!=(32u<<gra_lens_res))) gra_probe_reset();
    if(gra_lens_mode!=2) {
        gra_probe_mix=gra_lens_mode==0 ? -1.f : 0.f;
        return;
    }
    if(!lens || !g_pGamePersistent) return;
    const bool passive=g_pGamePersistent->m_pGShaderConstants->hud_fov_params.z>0.5f;
    if(!passive && g_pGamePersistent->m_pGShaderConstants->hud_params.x>=0.65f) return;
    if(!checked) {
        string_path resolved;
        enabled=FS.exist(resolved,"$game_shaders$","r3\\gra_lens_cube.h");
        checked=true;
    }
    if(!enabled) return;
    if(!probe) {
        probe=std::make_unique<Probe>();
        probe->valid=probe->init();
        if(!probe->valid) Msg("! [LensCube] initialization failed, using sky");
    }
    if(probe->valid) probe->render();
}
