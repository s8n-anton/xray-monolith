#pragma once

// Legacy 3DSS IDs are a config and shader ABI.
enum class SvpReticleType : int
{
    Screen = 6,
    FlatScreen = 8,
    Magnifier = 10,
};

struct SvpOpticProfile
{
    Fvector4 objective_offset{};
    float objective_mm = 0.f;
    float middle_grey = 0.f;
    float adapt_speed = 0.f;
    float zero_m = -1.f; // use the global setting unless a section supplies a value
    float reflections = 0.35f;
    float distortion = 0.35f;
    float wear = 1.f;
    float curvature = 1.f;
    float switch_time = 0.2f;
    bool reticle_uses_sun = false;
    bool reflex_in_capture = false;
};

struct SvpShotSight
{
    Fvector position{}, direction{};
    u32 frame = 0;
    u32 session = 0;
    u32 revision = 0;
    u16 weapon = u16(-1);
};

void PublishSvpShotSight(const SvpShotSight& sight);
bool ReadSvpShotSight(SvpShotSight& sight, u32 frame, u32 session, u32 revision, u16 weapon);

void PublishSvpOpticProfile(const SvpOpticProfile& profile, u32 frame);
bool ReadSvpOpticProfile(SvpOpticProfile& profile, u32 frame);
