// sfxgen.cpp
// Build: g++ -std=c++17 -O2 sfxgen.cpp tone_plugin.cpp whitenoise_plugin.cpp campfire_plugin.cpp -o sfxgen
//
// Examples:
//   ./sfxgen tone --output out.wav --duration 3.0 --samplerate 48000 --freq 440 --amp 0.25
//   ./sfxgen whitenoise --output out.wav --duration 5.0 --amp 0.2 --seed 123
//   ./sfxgen campfire --output out.wav --crackle-rate 45 --hiss 0.25
//   ./sfxgen tone --help
//   ./sfxgen --doc-json sfxgen_plugins.json
//
// Notes:
// - Offline renderer: generates mono WAV (16-bit PCM).
// - Plugin params are --key value pairs after standard options.
// - Safe, minimal dependencies: standard library only.

#include "sfxgen.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

// --------------------------- Utility: param parsing ---------------------------

double get_double(const ParamMap& params, const std::string& key, double def) {
    auto it = params.find(key);
    if (it == params.end()) return def;
    return std::stod(it->second);
}

int get_int(const ParamMap& params, const std::string& key, int def) {
    auto it = params.find(key);
    if (it == params.end()) return def;
    return std::stoi(it->second);
}

bool get_bool(const ParamMap& params, const std::string& key, bool def) {
    auto it = params.find(key);
    if (it == params.end()) return def;
    std::string v = it->second;
    for (char& c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (v == "1" || v == "true" || v == "yes" || v == "on") return true;
    if (v == "0" || v == "false" || v == "no" || v == "off") return false;
    return std::stoi(it->second) != 0;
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
    if (x <= -1.0f) return std::numeric_limits<std::int16_t>::min();
    if (x >= 1.0f) return std::numeric_limits<std::int16_t>::max();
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

    out.write("RIFF", 4);
    write_u32(out, riff_chunk_size);
    out.write("WAVE", 4);

    out.write("fmt ", 4);
    write_u32(out, 16);
    write_u16(out, 1);
    write_u16(out, num_channels);
    write_u32(out, static_cast<std::uint32_t>(sample_rate));
    write_u32(out, byte_rate);
    write_u16(out, block_align);
    write_u16(out, bits_per_sample);

    out.write("data", 4);
    write_u32(out, data_bytes);

    for (float f : samples) {
        std::int16_t s = float_to_pcm16(f);
        out.put(static_cast<char>(s & 0xFF));
        out.put(static_cast<char>((s >> 8) & 0xFF));
    }
}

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

// --------------------------- Docs JSON ----------------------------------------

static void json_string(std::ostream& out, const std::string& s) {
    out.put('"');
    for (unsigned char c : s) {
        switch (c) {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\b': out << "\\b"; break;
        case '\f': out << "\\f"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if (c < 0x20) {
                out << "\\u00";
                const char* hex = "0123456789abcdef";
                out << hex[(c >> 4) & 0x0F] << hex[c & 0x0F];
            } else {
                out.put(static_cast<char>(c));
            }
        }
    }
    out.put('"');
}

static void write_docs_json(const PluginFactory& pf, std::ostream& out) {
    auto names = pf.list();
    out << "{\n  \"plugins\": [\n";
    bool first_plugin = true;
    for (const auto& name : names) {
        auto plugin = pf.create(name);
        if (!plugin) continue;
        if (!first_plugin) out << ",\n";
        first_plugin = false;

        out << "    {\n";
        out << "      \"name\": ";
        json_string(out, plugin->name());
        out << ",\n      \"description\": ";
        json_string(out, plugin->description());
        out << ",\n      \"options\": [\n";

        auto opts = plugin->options();
        for (size_t i = 0; i < opts.size(); ++i) {
            const auto& opt = opts[i];
            out << "        {\n";
            out << "          \"name\": ";
            json_string(out, opt.name);
            out << ",\n          \"type\": ";
            json_string(out, opt.type);
            out << ",\n          \"description\": ";
            json_string(out, opt.description);
            out << ",\n          \"default\": ";
            json_string(out, opt.default_value);
            out << ",\n          \"has_range\": " << (opt.has_range ? "true" : "false");
            out << ",\n          \"range_low\": " << opt.range_low;
            out << ",\n          \"range_high\": " << opt.range_high << "\n";
            out << "        }";
            if (i + 1 < opts.size()) out << ",";
            out << "\n";
        }

        out << "      ]\n";
        out << "    }";
    }
    out << "\n  ]\n}\n";
}

// --------------------------- CLI ----------------------------------------------

static std::string range_string(const PluginOption& opt) {
    if (!opt.has_range) return "";
    std::ostringstream oss;
    oss << opt.range_low << " .. " << opt.range_high;
    return oss.str();
}

static void print_plugin_help(const ISoundPlugin& plugin) {
    std::cerr << "Plugin: " << plugin.name() << "\n";
    std::cerr << plugin.description() << "\n\n";
    std::cerr << "Options:\n";
    std::cerr << "  --output <path>      Output WAV path (required)\n";
    std::cerr << "  --duration <sec>     Duration in seconds (default: 10.0)\n";
    std::cerr << "  --samplerate <hz>    Sample rate (default: 48000)\n";
    std::cerr << "  --help               Show this help\n\n";

    auto opts = plugin.options();
    if (opts.empty()) {
        std::cerr << "No plugin-specific options.\n";
        return;
    }

    size_t w_name = 0;
    size_t w_type = 0;
    size_t w_def = 0;
    size_t w_range = 0;
    for (const auto& opt : opts) {
        w_name = std::max(w_name, opt.name.size());
        w_type = std::max(w_type, opt.type.size());
        w_def = std::max(w_def, opt.default_value.size());
        w_range = std::max(w_range, range_string(opt).size());
    }

    std::cerr << std::left
              << "  " << std::setw(static_cast<int>(w_name)) << "Option"
              << "  " << std::setw(static_cast<int>(w_type)) << "Type"
              << "  " << std::setw(static_cast<int>(w_def)) << "Default"
              << "  " << std::setw(static_cast<int>(w_range)) << "Range"
              << "  Description\n";
    std::cerr << "  " << std::string(w_name + w_type + w_def + w_range + 12, '-') << "\n";

    for (const auto& opt : opts) {
        std::cerr << "  " << std::setw(static_cast<int>(w_name)) << opt.name
                  << "  " << std::setw(static_cast<int>(w_type)) << opt.type
                  << "  " << std::setw(static_cast<int>(w_def)) << opt.default_value
                  << "  " << std::setw(static_cast<int>(w_range)) << range_string(opt)
                  << "  " << opt.description << "\n";
    }
}

static void print_usage(const PluginFactory& pf) {
    std::cerr
        << "Usage:\n"
        << "  sfxgen <plugin> --output <output.wav> [--duration <sec>] [--samplerate <hz>] [--param value ...]\n"
        << "  sfxgen <plugin> --help\n"
        << "  sfxgen --doc-json [output.json]\n\n"
        << "Plugins:\n";
    for (const auto& n : pf.list()) std::cerr << "  - " << n << "\n";
    std::cerr
        << "\nExamples:\n"
        << "  sfxgen tone --output out.wav --duration 3.0 --samplerate 48000 --freq 440 --amp 0.25\n"
        << "  sfxgen whitenoise --output out.wav --duration 5.0 --amp 0.2 --seed 123\n"
        << "  sfxgen campfire --output out.wav --crackle-rate 45 --hiss 0.25\n"
        << "  sfxgen --doc-json sfxgen_plugins.json\n";
}

int main(int argc, char** argv) {
    try {
        PluginFactory& pf = PluginFactory::instance();

        if (argc >= 2) {
            std::string first = argv[1];
            if (first == "--help" || first == "-h") {
                print_usage(pf);
                return 0;
            }
            if (first == "--doc-json") {
                std::string out_path;
                if (argc >= 3) out_path = argv[2];
                if (!out_path.empty()) {
                    std::ofstream out(out_path);
                    if (!out) throw std::runtime_error("Failed to open output: " + out_path);
                    write_docs_json(pf, out);
                } else {
                    write_docs_json(pf, std::cout);
                }
                return 0;
            }
        }

        if (argc < 2) {
            print_usage(pf);
            return 1;
        }

        std::string plugin_name = argv[1];

        auto plugin = pf.create(plugin_name);
        if (!plugin) {
            std::ostringstream oss;
            oss << "Unknown plugin '" << plugin_name << "'.";
            throw std::runtime_error(oss.str());
        }

        std::string out_path;
        double duration = 10.0;
        int sample_rate = 48000;
        bool wants_help = false;
        ParamMap params;

        for (int i = 2; i < argc; ++i) {
            std::string key = argv[i];
            if (key == "--help") {
                wants_help = true;
                continue;
            }
            if (key == "--output") {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for --output.");
                out_path = argv[++i];
                continue;
            }
            if (key == "--duration") {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for --duration.");
                duration = std::stod(argv[++i]);
                continue;
            }
            if (key == "--samplerate") {
                if (i + 1 >= argc) throw std::runtime_error("Missing value for --samplerate.");
                sample_rate = std::stoi(argv[++i]);
                continue;
            }
            if (key.rfind("--", 0) != 0 || key.size() <= 2) {
                throw std::runtime_error("Invalid param '" + key + "'. Expected --name value.");
            }
            if (i + 1 >= argc) {
                throw std::runtime_error("Missing value for param '" + key + "'.");
            }
            std::string value = argv[++i];
            if (value.rfind("--", 0) == 0) {
                throw std::runtime_error("Missing value for param '" + key + "'.");
            }
            params[key.substr(2)] = std::move(value);
        }

        if (wants_help) {
            print_plugin_help(*plugin);
            return 0;
        }

        if (out_path.empty()) {
            throw std::runtime_error("--output is required.");
        }
        if (sample_rate < 8000 || sample_rate > 192000) {
            throw std::runtime_error("Sample rate out of a reasonable range (8000..192000).");
        }
        if (duration <= 0.0) {
            throw std::runtime_error("Duration must be > 0.");
        }

        plugin->configure(params, sample_rate);

        auto samples = render(*plugin, duration, sample_rate);
        write_wav_pcm16_mono(out_path, samples, sample_rate);

        std::cerr << "Wrote " << out_path << " (" << samples.size() << " samples @ " << sample_rate << " Hz)\n";
        return 0;

    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        std::cerr << "Tip: run with --help to see usage.\n";
        return 1;
    }
}
