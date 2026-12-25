#pragma once

#ifdef USE_DX11
#include <algorithm>
namespace sky_residency {
// Keep the blend with the published textures, independently of simulation time.
struct blend_state {
    float last = 0.f;
    bool holding = false;

    void publish(bool ready, float weight) {
        if (ready) last = weight;
        holding = !ready;
    }
    float value(float weight) const { return holding ? last : weight; }
};

template <class Weather, class Descriptor>
auto next_weather(Weather& weather, Descriptor* current) -> Descriptor* {
    if (weather.empty() || !current) return nullptr;
    auto it = std::find(weather.begin(), weather.end(), current);
    if (it != weather.end()) ++it;
    else {
        // Deferred cycle change: the current endpoint still belongs to the old cycle.
        it = std::upper_bound(weather.begin(), weather.end(), current->exec_time,
            [](float time, const Descriptor* d) { return time < d->exec_time; });
    }
    return it == weather.end() ? weather.front() : *it;
}
}
float sky_texture_weight(float weather_weight);
#else
inline float sky_texture_weight(float weather_weight) { return weather_weight; }
#endif
