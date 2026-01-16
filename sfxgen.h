#ifndef SFXGEN_H
#define SFXGEN_H

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

static constexpr double kPi = 3.1415926535897932384626433832795;

using ParamMap = std::unordered_map<std::string, std::string>;

double get_double(const ParamMap& params, const std::string& key, double def);
int get_int(const ParamMap& params, const std::string& key, int def);
bool get_bool(const ParamMap& params, const std::string& key, bool def);

struct RenderContext {
    int sample_rate = 48000;
    std::uint64_t sample_index = 0;
    double time_seconds() const { return static_cast<double>(sample_index) / sample_rate; }
};

struct PluginOption {
    std::string name;         // "--freq"
    std::string type;         // "int", "float", "string", "boolean"
    double range_low = 0.0;
    double range_high = 0.0;
    bool has_range = false;
    std::string description;
    std::string default_value;
};

class ISoundPlugin {
public:
    virtual ~ISoundPlugin() = default;
    virtual std::string name() const = 0;
    virtual std::string description() const = 0;
    virtual std::vector<PluginOption> options() const { return {}; }
    virtual void configure(const ParamMap& params, int sample_rate) = 0;
    virtual float next_sample(RenderContext& ctx) = 0;
};

class PluginFactory {
public:
    using Creator = std::function<std::unique_ptr<ISoundPlugin>()>;

    static PluginFactory& instance() {
        static PluginFactory factory;
        return factory;
    }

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
        for (const auto& kv : creators_) out.push_back(kv.first);
        return out;
    }

private:
    std::map<std::string, Creator> creators_;
};

#define REGISTER_PLUGIN(PluginClass, name_literal) \
    namespace { \
        struct PluginClass##Registrar { \
            PluginClass##Registrar() { \
                PluginFactory::instance().register_plugin(name_literal, \
                    []() -> std::unique_ptr<ISoundPlugin> { return std::make_unique<PluginClass>(); }); \
            } \
        }; \
        static PluginClass##Registrar global_##PluginClass##Registrar; \
    }

#endif // SFXGEN_H
