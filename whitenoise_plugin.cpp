// whitenoise_plugin.cpp

#include "sfxgen.h"
#include <random>
#include <stdexcept>

class WhiteNoisePlugin final : public ISoundPlugin {
public:
    std::string name() const override { return "whitenoise"; }
    std::string description() const override { return "White noise (uniform -1..1)."; }

    std::vector<PluginOption> options() const override {
        return {
            {"--amp", "float", 0.0, 10.0, true, "Amplitude (0.0 to ~1.0 recommended)", "0.2"},
            {"--seed", "int", 0.0, 2147483647.0, true, "RNG seed (0 => random)", "0"},
        };
    }

    void configure(const ParamMap& params, int sample_rate) override {
        (void)sample_rate;
        amp_ = get_double(params, "amp", 0.2);
        int seed = get_int(params, "seed", 0);
        if (amp_ < 0.0) throw std::runtime_error("whitenoise: amp must be >= 0");
        if (seed == 0) {
            std::random_device rd;
            rng_.seed(rd());
        } else {
            rng_.seed(static_cast<std::uint32_t>(seed));
        }
    }

    float next_sample(RenderContext&) override {
        float x = dist_(rng_);
        return x * static_cast<float>(amp_);
    }

private:
    double amp_ = 0.2;
    std::mt19937 rng_{123456u};
    std::uniform_real_distribution<float> dist_{-1.0f, 1.0f};
};

REGISTER_PLUGIN(WhiteNoisePlugin, "whitenoise");
