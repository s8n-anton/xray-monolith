#include "../src/Layers/xrRenderPC_R4/svp_viewport_history.h"

constexpr SvpViewRoute ads{1, 2, false};
constexpr SvpViewRoute adsReentered{3, 2, false};
constexpr SvpViewRoute sensor{2, 2, true};
constexpr SvpViewRoute eyepiece{1, 1, false};

static_assert(CanReplaySvp(true, ads, ads));
static_assert(CanReplaySvp(true, sensor, sensor));
static_assert(!CanReplaySvp(false, ads, ads));
static_assert(!CanReplaySvp(false, sensor, sensor));
static_assert(!CanReplaySvp(true, ads, adsReentered));
static_assert(!CanReplaySvp(true, sensor, adsReentered));
static_assert(!CanReplaySvp(true, ads, eyepiece));

constexpr bool test_disc_resolution_after_first_settle()
{
    SvpDiscResolution resolution;
    return resolution.Lock(ads, 0, 0, 0.f) == 0.f
        && resolution.Lock(ads, 0, 0, 320.f) == 0.f
        && resolution.Lock(adsReentered, 0, 0, 320.f) == 320.f
        && resolution.Lock(adsReentered, 0, 0, 420.f) == 320.f;
}

constexpr bool test_disc_resolution_on_view_changes()
{
    SvpDiscResolution resolution;
    if (resolution.Lock(ads, 1, 1, 320.f) != 320.f
        || resolution.Lock(ads, 2, 1, 320.f) != 0.f
        || resolution.Lock(ads, 2, 2, 240.f) != 0.f
        || resolution.Lock({1, 2, true}, 2, 2, 240.f) != 240.f)
        return false;
    resolution.Reset();
    return resolution.Lock({1, 2, true}, 2, 2, 380.f) == 380.f;
}

static_assert(test_disc_resolution_after_first_settle());
static_assert(test_disc_resolution_on_view_changes());

constexpr bool test_cancelled_view()
{
    SvpViewportHistory history;
    return !history.Advance(false, 10, {}, 0)
        && history.Advance(true, 11, ads, 1)
        && !history.Advance(true, 12, ads, 1)
        && history.Advance(false, 13, ads, 1)
        && !history.Advance(false, 14, ads, 1)
        && history.Advance(true, 15, ads, 1);
}

constexpr bool test_optic_and_target_changes()
{
    SvpViewportHistory history;
    return history.Advance(true, 20, ads, 1)
        && history.Advance(true, 21, ads, 2)
        && history.Advance(true, 22, ads, 2, true)
        && !history.Advance(true, 23, ads, 2)
        && history.Advance(true, 24, eyepiece, 2)
        && history.Advance(true, 27, eyepiece, 2);
}

constexpr bool test_sensor_transitions()
{
    SvpViewportHistory history;
    return history.Advance(true, 30, sensor, 2)
        && !history.Advance(true, 31, sensor, 2)
        && history.Advance(true, 32, adsReentered, 2)
        && !history.Advance(true, 33, adsReentered, 2)
        && history.Advance(true, 34, {4, 2, true}, 2);
}

static_assert(test_cancelled_view());
static_assert(test_optic_and_target_changes());
static_assert(test_sensor_transitions());

constexpr bool test_optical_pose_after_sight_switch()
{
    SvpOpticalContinuity geometry;
    return !geometry.Advance(10, 1, 2, 1)
        && geometry.Advance(11, 1, 2, 1)
        && !geometry.Advance(12, 3, 2, 3)
        && geometry.Advance(13, 3, 2, 3)
        && !geometry.Advance(240, 5, 2, 5)
        && !geometry.Advance(241, 5, 2, 6)
        && !geometry.Advance(242, 5, 3, 6)
        && geometry.Advance(243, 5, 3, 6);
}

static_assert(test_optical_pose_after_sight_switch());
