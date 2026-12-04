#pragma once
#include <atomic>
#include <cmath>

extern std::atomic<int> g_sound_occlusion_cache_enabled;
extern std::atomic<unsigned> g_sound_occlusion_cache_generation;

// One value per emitter, no shared query results or engine objects.
struct SoundOcclusionCacheState
{
    float value = 1.f;
    float remaining = 0.f;
    unsigned generation = 0;
    bool valid = false;

    void Invalidate() { valid = false; remaining = 0.f; }
    bool NeedsRefresh(float dt, unsigned epoch, bool displaced)
    {
        if (!std::isfinite(dt) || dt < 0.f)
            Invalidate();
        else
            remaining -= dt;
        return !valid || generation != epoch || displaced || remaining <= 0.000001f;
    }
    void Store(float result, unsigned epoch)
    {
        value = result;
        generation = epoch;
        remaining = 0.05f;
        valid = true;
    }
};
