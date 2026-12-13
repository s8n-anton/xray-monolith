#pragma once

// Keep the full pass while even a deferred light or a fading slot might use it.
namespace gra_sss
{
    template<class Package>
    inline bool empty(const Package& lights)
    {
        return lights.v_point.empty() && lights.v_spot.empty() && lights.v_shadowed.empty();
    }

    template<class Package, class Light>
    inline bool can_skip(const Package& normal, const Package& pending, Light* const (&slots)[8])
    {
        if (!gra_sss::empty(normal) || !gra_sss::empty(pending)) return false;
        for (auto* light : slots)
            if (light) return false;
        return true;
    }
}
