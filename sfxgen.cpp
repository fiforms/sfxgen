// sfxgen.cpp
// Build: g++ -std=c++17 -O2 sfxgen.cpp -o sfxgen
//
// Examples:
//   ./sfxgen tone out.wav 3.0 48000 freq=440 amp=0.25
//   ./sfxgen whitenoise out.wav 5.0 48000 amp=0.2 seed=123
//   ./sfxgen campfire out.wav 10.0 48000 amp=0.6 crackle_rate=45 hiss=0.25
//
// Notes:
// - Offline renderer: generates mono WAV (16-bit PCM).
// - Plugin params are key=value pairs after the required args.
// - Safe, minimal dependencies: standard library only.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

static constexpr double kPi = 3.1415926535897932384626433832795;

// --------------------------- Utility: param parsing ---------------------------

static std::unordered_map<std::string, std::string> parse_kv(int argc, char** argv, int start_index) {
    std::unordered_map<std::string, std::string> kv;
    for (int i = start_index; i < argc; ++i) {
        std::string s = argv[i];
        auto pos = s.find('=');
        if (pos == std::string::npos || pos == 0 || pos == s.size() - 1) {
            throw std::runtime_error("Invalid param '" + s + "'. Expected key=value.");
        }
        kv.emplace(s.substr(0, pos), s.substr(pos + 1));
    }
    return kv;
}

static double get_double(const std::unordered_map<std::string, std::string>& kv,
                         const std::string& key,
                         double def) {
    auto it = kv.find(key);
    if (it == kv.end()) return def;
    return std::stod(it->second);
}

static int get_int(const std::unordered_map<std::string, std::string>& kv,
                   const std::string& key,
                   int def) {
    auto it = kv.find(key);
    if (it == kv.end()) return def;
    return std::stoi(it->second);
}

// --------------------------- WAV writer (mono, PCM16) -------------------------

static void write_u16(std::ofstream& out, std::uint16_t v) {
    out.put(static_cast<char>(v & 0xFF));
    out.put(static_cast<char>((v >> 8) & 0xFF));
}
static void write_u32(std::ofstream& out, std::uint32_t v) {
    out.put(static_cast<char>(v & 0xFF));
    out.put(static_cast<char>((v >> 8) & 0xFF));
    out.put(static_cast<char>((v >> 16) & 0xFF));
    out.put(static_cast<char>((v >> 24) & 0xFF));
}

static std::int16_t float_to_pcm16(float x) {
    x = std::clamp(x, -1.0f, 1.0f);
    // Use symmetric range; -1 maps to -32768, +1 maps to +32767
    if (x <= -1.0f) return std::numeric_limits<std::int16_t>::min();
    if (x >= 1.0f)  return std::numeric_limits<std::int16_t>::max();
    return static_cast<std::int16_t>(std::lrintf(x * 32767.0f));
}

static void write_wav_pcm16_mono(const std::string& path,
                                const std::vector<float>& samples,
                                int sample_rate) {
    if (sample_rate <= 0) throw std::runtime_error("Invalid sample rate.");

    std::ofstream out(path, std::ios::binary);
    if (!out) throw std::runtime_error("Failed to open output: " + path);

    const std::uint16_t num_channels = 1;
    const std::uint16_t bits_per_sample = 16;
    const std::uint16_t block_align = num_channels * (bits_per_sample / 8);
    const std::uint32_t byte_rate = sample_rate * block_align;

    const std::uint32_t data_bytes = static_cast<std::uint32_t>(samples.size() * sizeof(std::int16_t));
    const std::uint32_t riff_chunk_size = 4 + (8 + 16) + (8 + data_bytes);

    // RIFF header
    out.write("RIFF", 4);
    write_u32(out, riff_chunk_size);
    out.write("WAVE", 4);

    // fmt chunk
    out.write("fmt ", 4);
    write_u32(out, 16);                 // PCM
    write_u16(out, 1);                  // AudioFormat = 1 (PCM)
    write_u16(out, num_channels);
    write_u32(out, static_cast<std::uint32_t>(sample_rate));
    write_u32(out, byte_rate);
    write_u16(out, block_align);
    write_u16(out, bits_per_sample);

    // data chunk
    out.write("data", 4);
    write_u32(out, data_bytes);

    for (float f : samples) {
        std::int16_t s = float_to_pcm16(f);
        out.put(static_cast<char>(s & 0xFF));
        out.put(static_cast<char>((s >> 8) & 0xFF));
    }
}

// --------------------------- Plugin interface --------------------------------

struct RenderContext {
    int sample_rate = 48000;
    std::uint64_t sample_index = 0;
    double time_seconds() const { return static_cast<double>(sample_index) / sample_rate; }
};

class ISoundPlugin {
public:
    virtual ~ISoundPlugin() = default;
    virtual std::string name() const = 0;
    virtual void configure(const std::unordered_map<std::string, std::string>& params, int sample_rate) = 0;
    virtual float next_sample(RenderContext& ctx) = 0; // mono sample in [-1, 1]
};

// --------------------------- Plugin: Tone (sine) ------------------------------

class TonePlugin final : public ISoundPlugin {
public:
    std::string name() const override { return "tone"; }

    void configure(const std::unordered_map<std::string, std::string>& params, int sample_rate) override {
        (void)sample_rate;
        freq_ = get_double(params, "freq", 440.0);
        amp_  = get_double(params, "amp",  0.2);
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
    double amp_  = 0.2;
    double phase_ = 0.0;
};

// --------------------------- Plugin: White Noise ------------------------------

class WhiteNoisePlugin final : public ISoundPlugin {
public:
    std::string name() const override { return "whitenoise"; }

    void configure(const std::unordered_map<std::string, std::string>& params, int sample_rate) override {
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
        float x = dist_(rng_); // [-1, 1]
        return x * static_cast<float>(amp_);
    }

private:
    double amp_ = 0.2;
    std::mt19937 rng_{123456u};
    std::uniform_real_distribution<float> dist_{-1.0f, 1.0f};
};

// --------------------------- Small DSP helpers --------------------------------

// One-pole lowpass filter: y[n] = y[n-1] + a*(x[n]-y[n-1])
struct OnePoleLP {
    float a = 0.01f;
    float y = 0.0f;
    void set_cutoff_hz(float cutoff_hz, int sr) {
        // a = 1 - exp(-2*pi*fc/sr)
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

// --------------------------- Plugin: Campfire Crackle --------------------------
//
// Model (pragmatic, not physically perfect):
// - Base "bed": lowpassed noise for gentle rumble.
// - "Hiss": highpassed noise for airy presence.
// - Crackles: random impulses with exponential decay (short pops),
//   sometimes shaped (a few ms) and band-limited by filters.
//
// Tunables:
//   amp           overall output scaling (default 0.6)
//   bed           level of low rumble (default 0.15)
//   hiss          level of hiss layer (default 0.0006)
//   crackle       level of crackle pops (default 0.90)
//   crackle_rate  average pops per second (Poisson-ish) (default 12)
//   spark_rate    smaller crackles per second (default crackle_rate*5)
//   seed          rng seed (0 => random) (default 0)

class CampfirePlugin final : public ISoundPlugin {
public:
    std::string name() const override { return "campfire"; }

    void configure(const std::unordered_map<std::string, std::string>& params, int sample_rate) override {
        sr_ = sample_rate;

        amp_          = get_double(params, "amp", 0.6);
        bed_level_    = get_double(params, "bed", 0.15);
        hiss_level_   = get_double(params, "hiss", 0.0006);
        crackle_lvl_  = get_double(params, "crackle", 0.90);
        crackle_rate_ = get_double(params, "crackle_rate", 12.0);
        spark_rate_   = get_double(params, "spark_rate", crackle_rate_ * 5.0);
        debug_        = get_int(params, "debug", 0) != 0;
        debug_interval_sec_ = get_double(params, "debug_interval", 1.0);

        int seed = get_int(params, "seed", 0);
        if (seed == 0) {
            std::random_device rd;
            rng_.seed(rd());
        } else {
            rng_.seed(static_cast<std::uint32_t>(seed));
        }

        if (amp_ < 0.0) throw std::runtime_error("campfire: amp must be >= 0");
        if (crackle_rate_ < 0.0) throw std::runtime_error("campfire: crackle_rate must be >= 0");
        if (spark_rate_ < 0.0) throw std::runtime_error("campfire: spark_rate must be >= 0");
        if (debug_interval_sec_ <= 0.0) throw std::runtime_error("campfire: debug_interval must be > 0");

        // Filters tuned for "fire-ish" character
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
        // White noise source
        float n = uni_(rng_); // [-1,1]

        // Bed: lowpassed noise (rumble)
        float bed = bed_lp_.process(n);
        float bed_mod = 0.65f + 0.35f * bed_mod_lp_.process(std::abs(n));
        bed *= bed_mod * static_cast<float>(bed_level_);

        // Hiss: highpassed noise, slightly rectified for texture
        float hiss = hiss_hp_.process(n);
        hiss = std::tanh(hiss * 1.5f); // tame harshness a bit
        hiss *= static_cast<float>(hiss_level_);

        // Crackle: random pop triggers + short exponential decay
        trigger_pop_if_needed_();
        trigger_spark_if_needed_();

        float pop = pop_env_;
        // Add slight noisy modulation to the pop for realism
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

        // Update envelope
        pop_env_ *= pop_decay_;
        spark_env_ *= spark_decay_;

        float out = (bed + hiss + pop + spark + click) * static_cast<float>(amp_);

        // Soft clip to reduce digital overs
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

        // Probability of at least one event in this sample for a Poisson process:
        // p = 1 - exp(-lambda * dt)
        double dt = 1.0 / static_cast<double>(sr_);
        double p = 1.0 - std::exp(-crackle_rate_ * dt);

        // Potentially multiple pops: allow a second chance if probability is high.
        int max_trials = (p > 0.2) ? 2 : 1;

        for (int i = 0; i < max_trials; ++i) {
            double r = uni01_(rng_);
            if (r < p) {
                // Pop amplitude: heavy-tailed distribution (occasional big snaps)
                double u = std::max(1e-9, static_cast<double>(uni01_(rng_)));
                double snap = std::pow(u, -0.35) - 1.0; // heavy-ish tail
                snap = std::min(snap, 12.0);           // cap extremes

                float pop_amp = static_cast<float>(0.14 * snap); // base scaling

                // Pop decay time: 3ms .. 25ms
                double decay_ms = 3.0 + 22.0 * uni01_(rng_);
                double decay_samples = (decay_ms / 1000.0) * sr_;
                // decay per sample: exp(-1/decay_samples)
                float decay = static_cast<float>(std::exp(-1.0 / std::max(1.0, decay_samples)));

                // Add it to the envelope (overlap pops)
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

                // Spark decay time: 1ms .. 6ms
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

// --------------------------- Plugin registry ----------------------------------

class PluginFactory {
public:
    using Creator = std::function<std::unique_ptr<ISoundPlugin>()>;

    void register_plugin(const std::string& name, Creator c) {
        creators_[name] = std::move(c);
    }

    std::unique_ptr<ISoundPlugin> create(const std::string& name) const {
        auto it = creators_.find(name);
        if (it == creators_.end()) return nullptr;
        return (it->second)();
    }

    std::vector<std::string> list() const {
        std::vector<std::string> out;
        out.reserve(creators_.size());
        for (auto& kv : creators_) out.push_back(kv.first);
        std::sort(out.begin(), out.end());
        return out;
    }

private:
    std::map<std::string, Creator> creators_;
};

// --------------------------- Rendering ----------------------------------------

static std::vector<float> render(ISoundPlugin& plugin, double duration_sec, int sample_rate) {
    if (duration_sec <= 0.0) throw std::runtime_error("Duration must be > 0.");
    std::uint64_t total = static_cast<std::uint64_t>(std::llround(duration_sec * sample_rate));
    total = std::max<std::uint64_t>(1, total);

    std::vector<float> samples;
    samples.reserve(static_cast<size_t>(total));

    RenderContext ctx;
    ctx.sample_rate = sample_rate;
    ctx.sample_index = 0;

    for (std::uint64_t i = 0; i < total; ++i) {
        float s = plugin.next_sample(ctx);
        samples.push_back(s);
        ctx.sample_index++;
    }
    return samples;
}

// --------------------------- CLI ----------------------------------------------

static void print_usage(const PluginFactory& pf) {
    std::cerr
        << "Usage:\n"
        << "  sfxgen <plugin> <output.wav> <duration_sec> <sample_rate> [key=value ...]\n\n"
        << "Plugins:\n";
    for (const auto& n : pf.list()) std::cerr << "  - " << n << "\n";
    std::cerr
        << "\nExamples:\n"
        << "  sfxgen tone out.wav 3.0 48000 freq=440 amp=0.25\n"
        << "  sfxgen whitenoise out.wav 5.0 48000 amp=0.2 seed=123\n"
        << "  sfxgen campfire out.wav 10.0 48000 amp=0.6 crackle_rate=45 hiss=0.25\n";
}

int main(int argc, char** argv) {
    try {
        PluginFactory pf;
        pf.register_plugin("tone", [] { return std::make_unique<TonePlugin>(); });
        pf.register_plugin("whitenoise", [] { return std::make_unique<WhiteNoisePlugin>(); });
        pf.register_plugin("campfire", [] { return std::make_unique<CampfirePlugin>(); });

        if (argc < 5) {
            print_usage(pf);
            return 1;
        }

        std::string plugin_name = argv[1];
        std::string out_path = argv[2];
        double duration = std::stod(argv[3]);
        int sample_rate = std::stoi(argv[4]);
        if (sample_rate < 8000 || sample_rate > 192000) {
            throw std::runtime_error("Sample rate out of a reasonable range (8000..192000).");
        }

        auto plugin = pf.create(plugin_name);
        if (!plugin) {
            std::ostringstream oss;
            oss << "Unknown plugin '" << plugin_name << "'.";
            throw std::runtime_error(oss.str());
        }

        auto params = parse_kv(argc, argv, 5);
        plugin->configure(params, sample_rate);

        auto samples = render(*plugin, duration, sample_rate);
        write_wav_pcm16_mono(out_path, samples, sample_rate);

        std::cerr << "Wrote " << out_path << " (" << samples.size() << " samples @ " << sample_rate << " Hz)\n";
        return 0;

    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        std::cerr << "Tip: run without args to see usage.\n";
        return 1;
    }
}
