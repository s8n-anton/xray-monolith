#pragma once

struct SvpViewRoute
{
    unsigned adsSession = 0;
    int cameraMode = 0;
    bool electronic = false;

    constexpr bool operator==(const SvpViewRoute& other) const
    {
        return adsSession == other.adsSession && cameraMode == other.cameraMode && electronic == other.electronic;
    }
};

constexpr bool CanReplaySvp(bool freshCamera, const SvpViewRoute& requested, const SvpViewRoute& current)
{
    return freshCamera && requested == current;
}

class SvpDiscResolution
{
public:
    constexpr void Reset() { locked = false; }

    constexpr float Lock(const SvpViewRoute& route, unsigned opticEpoch, unsigned measuredEpoch, float measuredDisc)
    {
        if (!locked || !(route == lastRoute) || opticEpoch != lastOpticEpoch)
        {
            locked = true;
            lastRoute = route;
            lastOpticEpoch = opticEpoch;
            // A disc learned after the first capture applies at the next entry.
            disc = measuredEpoch == opticEpoch ? measuredDisc : 0.f;
        }
        return disc;
    }

private:
    bool locked = false;
    SvpViewRoute lastRoute;
    unsigned lastOpticEpoch = 0;
    float disc = 0.f;
};

class SvpViewportHistory
{
public:
    // Only views that actually rendered can supply history for the next frame.
    constexpr bool Advance(bool rendered, unsigned frame, const SvpViewRoute& route,
        unsigned opticEpoch, bool newTarget = false)
    {
        const bool reset = rendered != wasRendered || (rendered &&
            (frame != lastFrame + 1 || !(route == lastRoute) || opticEpoch != lastOpticEpoch || newTarget));
        wasRendered = rendered;
        lastFrame = frame;
        lastRoute = route;
        lastOpticEpoch = opticEpoch;
        return reset;
    }

private:
    bool wasRendered = false;
    unsigned lastFrame = 0;
    SvpViewRoute lastRoute;
    unsigned lastOpticEpoch = 0;
};

// Geometry filters may only reuse a sample from the preceding frame of this sight.
class SvpOpticalContinuity
{
public:
    constexpr bool Advance(unsigned frame, unsigned session, unsigned optic, unsigned revision)
    {
        const bool continuous = valid && frame == lastFrame + 1 && session == lastSession &&
            optic == lastOptic && revision == lastRevision;
        valid = true;
        lastFrame = frame;
        lastSession = session;
        lastOptic = optic;
        lastRevision = revision;
        return continuous;
    }

private:
    bool valid = false;
    unsigned lastFrame = 0;
    unsigned lastSession = 0;
    unsigned lastOptic = 0;
    unsigned lastRevision = 0;
};
