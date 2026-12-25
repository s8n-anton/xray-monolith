#define USE_DX11
#include "../src/Layers/xrRender/sky_blend.h"
#include <cassert>
#include <vector>

struct WeatherKey { float exec_time; };

int main() {
    using namespace sky_residency;
    blend_state blend;
    assert(blend.value(.25f) == .25f);
    blend.publish(true, .999f);
    for (int i=1; i<=60; ++i) {
        float weight = i * .0001f;
        blend.publish(false, weight);
        assert(blend.value(weight) == .999f);
    }
    blend.publish(true, .007f);
    assert(blend.value(.007f) == .007f);
    blend.publish(false, .4f);
    blend = {};
    assert(blend.value(.5f) == .5f);

    WeatherKey a{1}, b{12}, c{23}, other{12};
    std::vector<WeatherKey*> keys{&a, &b, &c};
    assert(next_weather(keys, &a) == &b);
    assert(next_weather(keys, &c) == &a);
    assert(next_weather(keys, &other) == &c);
    other.exec_time = 11.5f;
    assert(next_weather(keys, &other) == &b);
    other.exec_time = 23.5f;
    assert(next_weather(keys, &other) == &a);
    keys.clear();
    assert(!next_weather(keys, &other));
}
