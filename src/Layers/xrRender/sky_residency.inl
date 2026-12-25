#include <atomic>
#include "../../xrCore/_thread_types.h"
#include <memory>
#include <map>
#include <vector>

int ps_r4_sky_on_demand = 1;
void fix_texture_name(LPSTR fn);

namespace sky_residency {
// Private textures stay outside the global upload/eviction queues. Only the frame
// owner publishes them. Workers never touch the lists or the active mixer.
struct entry {
    ref_texture texture;
    u32 touched;
    std::atomic<bool> ready{false};
    entry(const ref_texture& t, u32 now) : texture(t), touched(now) {}
};
static std::map<xr_string,ref_texture> catalog;
static std::vector<std::unique_ptr<entry>> active;
static xr_task_group jobs;
static ref_texture shown[3][2];
static bool enabled=false;
static bool have_pair=false;
static blend_state blend;
static constexpr unsigned max_active=24;

static void create(ref_texture& dest, LPCSTR name) {
    if (!ps_r4_sky_on_demand || strchr(name,'$')) {
        dest.create(name);
        return;
    }
    string_path normalized;
    xr_strcpy(normalized,name);
    fix_texture_name(normalized);
    strlwr(normalized);
    auto& t=catalog[normalized];
    if (!t) {
        t=ref_texture(xr_new<CTexture>());
        t->set_name(normalized);
    }
    dest=t;
    enabled=true;
}

static bool request(const ref_texture& t,u32 now,bool immediate) {
    if (!t || (t->dwFlags & xr_resource_flagged::RF_REGISTERED)) return true;
    for (auto& item:active) {
        if (item->texture!=t) continue;
        item->touched=now;
        return item->ready.load(std::memory_order_acquire);
    }
    if (!immediate && active.size()>=max_active) return false;
    active.emplace_back(std::make_unique<entry>(t,now));
    auto* item=active.back().get();
    auto load=[item]() {
        item->texture->Load(false);
        item->ready.store(true,std::memory_order_release);
    };
    if (immediate) {
        load();
        return true;
    }
    jobs.run(load);
    return false;
}

static void resolve(dxEnvDescriptorMixerRender& mix, u32 now, float weight) {
    if (!enabled || mix.sky_r_textures.size()<2 || mix.sky_r_textures_env.size()<2 ||
        mix.clouds_r_textures.size()<2 || !mix.requested[0][0] || !mix.requested[0][1]) {
        blend.holding=false;
        return;
    }
    bool ready=true;
    for (auto& kind:mix.requested)
        for (auto& t:kind)
            ready &= request(t,now,!have_pair);
    if (!ready && !have_pair) return;
    blend.publish(ready, weight);
    STextureList* lists[]={&mix.sky_r_textures,&mix.sky_r_textures_env,&mix.clouds_r_textures};
    for (int k=0;k<3;++k) {
        for (int i=0;i<2;++i) {
            if (ready) shown[k][i]=mix.requested[k][i];
            else request(shown[k][i],now,false);
            (*lists[k])[i].second=shown[k][i];
        }
    }
    have_pair=true;
}

static void sweep(u32 now) {
    for (size_t i=0;i<active.size();) {
        auto& item=*active[i];
        if (item.ready.load(std::memory_order_acquire) && now-item.touched>10000) {
            item.texture->Unload();
            active.erase(active.begin()+i);
            continue;
        }
        ++i;
    }
}

void reset() {
    jobs.wait();
    for (auto& kind:shown) for (auto& t:kind) t.destroy();
    have_pair=false;
    blend = {};
    for (auto& item:active) item->texture->Unload();
    active.clear();
}

static void clear() {
    reset();
    catalog.clear();
    enabled=false;
}
}

float sky_texture_weight(float weather_weight) {
    return sky_residency::blend.value(weather_weight);
}

void dxEnvDescriptorMixerRender::remember_weather() {
    STextureList* lists[]={&sky_r_textures,&sky_r_textures_env,&clouds_r_textures};
    for (int k=0;k<3;++k)
        for (int i=0;i<2;++i)
            requested[k][i]=lists[k]->size()>size_t(i) ? (*lists[k])[i].second : ref_texture();
}
