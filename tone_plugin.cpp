// tone_plugin.cpp

#include "sfxgen.h"
#include <cmath>
#include <stdexcept>

class TonePlugin final : public ISoundPlugin {
public:
    std::string name() const override { return "tone"; }
    std::string description() const override { return "Pure sine tone."; }

    std::vector<PluginOption> options() const override {
        return {
            {"--freq", "float", 0.0, 200000.0, true, "Sine frequency in Hz", "440.0"},
            {"--amp", "float", 0.0, 10.0, true, "Amplitude (0.0 to ~1.0 recommended)", "0.2"},
        };
    }

    void configure(const ParamMap& params, int sample_rate) override {
        (void)sample_rate;
        freq_ = get_double(params, "freq", 440.0);
        amp_ = get_double(params, "amp", 0.2);
        phase_ = 0.0;
        if (freq_ <= 0.0) throw std::runtime_error("tone: freq must be > 0");
        if (amp_ < 0.0) throw std::runtime_error("tone: amp must be >= 0");
    }

    float next_sample(RenderContext& ctx) override {
        double phase_inc = 2.0 * kPi * freq_ / ctx.sample_rate;
        phase_ += phase_inc;
        if (phase_ > 2.0 * kPi) phase_ -= 2.0 * kPi;
        return static_cast<float>(amp_ * std::sin(phase_));
    }

private:
    double freq_ = 440.0;
    double amp_ = 0.2;
    double phase_ = 0.0;
};

REGISTER_PLUGIN(TonePlugin, "tone");
