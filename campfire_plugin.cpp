// campfire_plugin.cpp

#include "sfxgen.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <stdexcept>

// One-pole lowpass filter: y[n] = y[n-1] + a*(x[n]-y[n-1])
struct OnePoleLP {
    float a = 0.01f;
    float y = 0.0f;
    void set_cutoff_hz(float cutoff_hz, int sr) {
        float x = -2.0f * static_cast<float>(kPi) * cutoff_hz / static_cast<float>(sr);
        a = 1.0f - std::exp(x);
        a = std::clamp(a, 0.0f, 1.0f);
    }
    float process(float x) {
        y += a * (x - y);
        return y;
    }
};

// One-pole highpass via HP = x - LP(x)
struct OnePoleHP {
    OnePoleLP lp;
    void set_cutoff_hz(float cutoff_hz, int sr) { lp.set_cutoff_hz(cutoff_hz, sr); }
    float process(float x) { return x - lp.process(x); }
};

class CampfirePlugin final : public ISoundPlugin {
public:
    std::string name() const override { return "campfire"; }
    std::string description() const override {
        return "Crackling campfire: noise bed, hiss, and transient pops.";
    }

    std::vector<PluginOption> options() const override {
        return {
            {"--amp", "float", 0.0, 10.0, true, "Overall output scaling", "0.6"},
            {"--bed", "float", 0.0, 10.0, true, "Low rumble level", "0.15"},
            {"--hiss", "float", 0.0, 10.0, true, "High hiss level", "0.0006"},
            {"--crackle", "float", 0.0, 10.0, true, "Crackle pop level", "0.90"},
            {"--crackle-rate", "float", 0.0, 10000.0, true, "Average crackle pops per second", "12.0"},
            {"--spark-rate", "float", 0.0, 10000.0, true, "Smaller crackles per second", "60.0"},
            {"--seed", "int", 0.0, 2147483647.0, true, "RNG seed (0 => random)", "0"},
            {"--debug", "boolean", 0.0, 1.0, false, "Enable debug stats to stderr", "false"},
            {"--debug-interval", "float", 0.001, 60.0, true, "Debug interval in seconds", "1.0"},
        };
    }

    void configure(const ParamMap& params, int sample_rate) override {
        sr_ = sample_rate;

        amp_ = get_double(params, "amp", 0.6);
        bed_level_ = get_double(params, "bed", 0.15);
        hiss_level_ = get_double(params, "hiss", 0.0006);
        crackle_lvl_ = get_double(params, "crackle", 0.90);
        crackle_rate_ = get_double(params, "crackle-rate", 12.0);
        spark_rate_ = get_double(params, "spark-rate", crackle_rate_ * 5.0);
        debug_ = get_bool(params, "debug", false);
        debug_interval_sec_ = get_double(params, "debug-interval", 1.0);

        int seed = get_int(params, "seed", 0);
        if (seed == 0) {
            std::random_device rd;
            rng_.seed(rd());
        } else {
            rng_.seed(static_cast<std::uint32_t>(seed));
        }

        if (amp_ < 0.0) throw std::runtime_error("campfire: amp must be >= 0");
        if (crackle_rate_ < 0.0) throw std::runtime_error("campfire: crackle-rate must be >= 0");
        if (spark_rate_ < 0.0) throw std::runtime_error("campfire: spark-rate must be >= 0");
        if (debug_interval_sec_ <= 0.0) throw std::runtime_error("campfire: debug-interval must be > 0");

        bed_lp_.set_cutoff_hz(180.0f, sr_);
        bed_mod_lp_.set_cutoff_hz(2.0f, sr_);
        hiss_hp_.set_cutoff_hz(1400.0f, sr_);
        pop_hp_.set_cutoff_hz(320.0f, sr_);
        pop_lp_.set_cutoff_hz(2200.0f, sr_);
        spark_hp_.set_cutoff_hz(1200.0f, sr_);
        spark_lp_.set_cutoff_hz(6500.0f, sr_);

        pop_env_ = 0.0f;
        pop_decay_ = 0.0f;
        pop_click_env_ = 0.0f;
        pop_click_decay_ = std::exp(-1.0f / std::max(1.0f, 0.0006f * sr_));
        spark_env_ = 0.0f;
        spark_decay_ = 0.0f;
        sample_counter_ = 0;
        pop_count_interval_ = 0;
        spark_count_interval_ = 0;
        debug_interval_samples_ = std::max<std::uint64_t>(
            1, static_cast<std::uint64_t>(std::llround(debug_interval_sec_ * sr_)));

        if (debug_) {
            std::cerr
                << "[campfire] sr=" << sr_
                << " amp=" << amp_
                << " bed=" << bed_level_
                << " hiss=" << hiss_level_
                << " crackle=" << crackle_lvl_
                << " crackle_rate=" << crackle_rate_
                << " spark_rate=" << spark_rate_
                << " debug_interval=" << debug_interval_sec_
                << "\n";
        }
    }

    float next_sample(RenderContext&) override {
        float n = uni_(rng_);

        float bed = bed_lp_.process(n);
        float bed_mod = 0.65f + 0.35f * bed_mod_lp_.process(std::abs(n));
        bed *= bed_mod * static_cast<float>(bed_level_);

        float hiss = hiss_hp_.process(n);
        hiss = std::tanh(hiss * 1.5f);
        hiss *= static_cast<float>(hiss_level_);

        trigger_pop_if_needed_();
        trigger_spark_if_needed_();

        float pop = pop_env_;
        pop *= (0.6f + 0.4f * std::abs(uni_(rng_)));
        pop = pop_hp_.process(pop);
        pop = pop_lp_.process(pop);
        pop *= static_cast<float>(crackle_lvl_ * 1.2);

        float click = pop_click_env_;
        pop_click_env_ *= pop_click_decay_;

        float spark = spark_env_ * uni_(rng_);
        spark = spark_hp_.process(spark);
        spark = spark_lp_.process(spark);
        spark *= static_cast<float>(crackle_lvl_ * 0.8);

        pop_env_ *= pop_decay_;
        spark_env_ *= spark_decay_;

        float out = (bed + hiss + pop + spark + click) * static_cast<float>(amp_);
        out = std::tanh(out);

        if (debug_) {
            sample_counter_++;
            if (sample_counter_ % debug_interval_samples_ == 0) {
                double interval_sec = static_cast<double>(debug_interval_samples_) / sr_;
                double pops_per_sec = pop_count_interval_ / interval_sec;
                double sparks_per_sec = spark_count_interval_ / interval_sec;
                std::cerr
                    << "[campfire] pops_per_sec=" << pops_per_sec
                    << " sparks_per_sec=" << sparks_per_sec
                    << " pop_env=" << pop_env_
                    << " spark_env=" << spark_env_
                    << "\n";
                pop_count_interval_ = 0;
                spark_count_interval_ = 0;
            }
        }

        return out;
    }

private:
    void trigger_pop_if_needed_() {
        if (crackle_rate_ <= 0.0) return;

        double dt = 1.0 / static_cast<double>(sr_);
        double p = 1.0 - std::exp(-crackle_rate_ * dt);
        int max_trials = (p > 0.2) ? 2 : 1;

        for (int i = 0; i < max_trials; ++i) {
            double r = uni01_(rng_);
            if (r < p) {
                double u = std::max(1e-9, static_cast<double>(uni01_(rng_)));
                double snap = std::pow(u, -0.35) - 1.0;
                snap = std::min(snap, 12.0);

                float pop_amp = static_cast<float>(0.14 * snap);

                double decay_ms = 3.0 + 22.0 * uni01_(rng_);
                double decay_samples = (decay_ms / 1000.0) * sr_;
                float decay = static_cast<float>(std::exp(-1.0 / std::max(1.0, decay_samples)));

                pop_env_ += pop_amp;
                pop_decay_ = std::max(pop_decay_, decay);
                pop_click_env_ += pop_amp * 0.9f;
                pop_count_interval_++;
            }
        }
    }

    void trigger_spark_if_needed_() {
        if (spark_rate_ <= 0.0) return;

        double dt = 1.0 / static_cast<double>(sr_);
        double p = 1.0 - std::exp(-spark_rate_ * dt);
        int max_trials = (p > 0.3) ? 2 : 1;

        for (int i = 0; i < max_trials; ++i) {
            double r = uni01_(rng_);
            if (r < p) {
                double u = std::max(1e-9, static_cast<double>(uni01_(rng_)));
                double spark = std::pow(u, -0.22) - 1.0;
                spark = std::min(spark, 5.0);

                float spark_amp = static_cast<float>(0.012 * spark);

                double decay_ms = 1.0 + 5.0 * uni01_(rng_);
                double decay_samples = (decay_ms / 1000.0) * sr_;
                float decay = static_cast<float>(std::exp(-1.0 / std::max(1.0, decay_samples)));

                spark_env_ += spark_amp;
                spark_decay_ = std::max(spark_decay_, decay);
                spark_count_interval_++;
            }
        }
    }

    int sr_ = 48000;

    double amp_ = 0.6;
    double bed_level_ = 0.01;
    double hiss_level_ = 0.01;
    double crackle_lvl_ = 0.95;
    double crackle_rate_ = 3.0;
    double spark_rate_ = 10.0;
    double debug_interval_sec_ = 1.0;
    bool debug_ = false;

    std::mt19937 rng_{123456u};
    std::uniform_real_distribution<float> uni_{-1.0f, 1.0f};
    std::uniform_real_distribution<float> uni01_{0.0f, 1.0f};

    OnePoleLP bed_lp_;
    OnePoleLP bed_mod_lp_;
    OnePoleHP hiss_hp_;
    OnePoleHP pop_hp_;
    OnePoleLP pop_lp_;
    OnePoleHP spark_hp_;
    OnePoleLP spark_lp_;

    float pop_env_ = 0.0f;
    float pop_decay_ = 0.0f;
    float pop_click_env_ = 0.0f;
    float pop_click_decay_ = 0.0f;
    float spark_env_ = 0.0f;
    float spark_decay_ = 0.0f;
    std::uint64_t sample_counter_ = 0;
    std::uint64_t debug_interval_samples_ = 48000;
    std::uint32_t pop_count_interval_ = 0;
    std::uint32_t spark_count_interval_ = 0;
};

REGISTER_PLUGIN(CampfirePlugin, "campfire");
