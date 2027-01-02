#pragma once

#include <cabbird/sdk/config_save_queue.hpp>
#include <cabbird/sdk/cpp.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace kibo_care {

inline constexpr std::uint32_t kDefaultCareKey = 0x77u; // VK_F8
inline constexpr char kConfigSchemaId[] = "kibo-care-settings";
inline constexpr std::uint32_t kConfigSchemaVersion = 1u;

struct Settings {
    int enabled{1};
    std::uint32_t careKey{kDefaultCareKey};

    int includeHomeStationed{1};
    int includeFormationPets{1};
    int includeShowPets{1};
    int includeAllOwnedPets{0};

    int petUntilDailyCap{1};
    int skipMaxFavorLevel{1};
    int skipCappedSameSpecies{1};
    int recordCaressCount{1};
    int showNativeHud{1};
    int interceptNativeCaress{1};
    int interceptPetsAll{1};
    int autoCareOnEnterHome{0};
    int onlyInHome{1};

    bool operator==(const Settings&) const = default;
};

inline bool IsValidBindKey(std::uint32_t vk) noexcept {
    if (vk == 0u) return true; // unbound allowed
    if (vk > 254u) return false;
    if (vk == 0x01u || vk == 0x02u || vk == 0x03u || vk == 0x07u || vk == 0x08u || vk == 0x1Bu || vk == 0x2Eu) {
        return false;
    }
    if (vk == 0x10u || vk == 0x11u || vk == 0x12u || vk == 0x5Bu || vk == 0x5Cu ||
        (vk >= 0xA0u && vk <= 0xA5u) || vk == 0x14u || vk == 0x90u || vk == 0x91u) {
        return false;
    }
    return true;
}

inline void Sanitize(Settings& s) noexcept {
    s.enabled = s.enabled ? 1 : 0;
    if (!IsValidBindKey(s.careKey)) s.careKey = kDefaultCareKey;

    s.includeHomeStationed = s.includeHomeStationed ? 1 : 0;
    s.includeFormationPets = s.includeFormationPets ? 1 : 0;
    s.includeShowPets = s.includeShowPets ? 1 : 0;
    s.includeAllOwnedPets = s.includeAllOwnedPets ? 1 : 0;

    s.petUntilDailyCap = s.petUntilDailyCap ? 1 : 0;
    s.skipMaxFavorLevel = s.skipMaxFavorLevel ? 1 : 0;
    s.skipCappedSameSpecies = s.skipCappedSameSpecies ? 1 : 0;
    s.recordCaressCount = s.recordCaressCount ? 1 : 0;
    s.showNativeHud = s.showNativeHud ? 1 : 0;
    s.interceptNativeCaress = s.interceptNativeCaress ? 1 : 0;
    s.interceptPetsAll = s.interceptPetsAll ? 1 : 0;
    s.autoCareOnEnterHome = s.autoCareOnEnterHome ? 1 : 0;
    s.onlyInHome = s.onlyInHome ? 1 : 0;
}

inline std::string_view ConfigSchemaJson() noexcept {
    return R"({
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "enabled": { "type": "integer", "minimum": 0, "maximum": 1 },
    "careKey": { "type": "integer", "minimum": 0, "maximum": 254 },
    "includeHomeStationed": { "type": "integer", "minimum": 0, "maximum": 1 },
    "includeFormationPets": { "type": "integer", "minimum": 0, "maximum": 1 },
    "includeShowPets": { "type": "integer", "minimum": 0, "maximum": 1 },
    "includeAllOwnedPets": { "type": "integer", "minimum": 0, "maximum": 1 },
    "petUntilDailyCap": { "type": "integer", "minimum": 0, "maximum": 1 },
    "skipMaxFavorLevel": { "type": "integer", "minimum": 0, "maximum": 1 },
    "skipCappedSameSpecies": { "type": "integer", "minimum": 0, "maximum": 1 },
    "recordCaressCount": { "type": "integer", "minimum": 0, "maximum": 1 },
    "showNativeHud": { "type": "integer", "minimum": 0, "maximum": 1 },
    "interceptNativeCaress": { "type": "integer", "minimum": 0, "maximum": 1 },
    "interceptPetsAll": { "type": "integer", "minimum": 0, "maximum": 1 },
    "autoCareOnEnterHome": { "type": "integer", "minimum": 0, "maximum": 1 },
    "onlyInHome": { "type": "integer", "minimum": 0, "maximum": 1 }
  },
  "required": [
    "enabled",
    "careKey",
    "includeHomeStationed",
    "includeFormationPets",
    "includeShowPets",
    "includeAllOwnedPets",
    "petUntilDailyCap",
    "skipMaxFavorLevel",
    "recordCaressCount",
    "showNativeHud",
    "interceptNativeCaress",
    "interceptPetsAll",
    "autoCareOnEnterHome",
    "onlyInHome"
  ]
})";
}

inline std::string SerializeSettings(const Settings& raw) {
    Settings s = raw;
    Sanitize(s);
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "{"
        << "\"enabled\":" << s.enabled << ","
        << "\"careKey\":" << s.careKey << ","
        << "\"includeHomeStationed\":" << s.includeHomeStationed << ","
        << "\"includeFormationPets\":" << s.includeFormationPets << ","
        << "\"includeShowPets\":" << s.includeShowPets << ","
        << "\"includeAllOwnedPets\":" << s.includeAllOwnedPets << ","
        << "\"petUntilDailyCap\":" << s.petUntilDailyCap << ","
        << "\"skipMaxFavorLevel\":" << s.skipMaxFavorLevel << ","
        << "\"skipCappedSameSpecies\":" << s.skipCappedSameSpecies << ","
        << "\"recordCaressCount\":" << s.recordCaressCount << ","
        << "\"showNativeHud\":" << s.showNativeHud << ","
        << "\"interceptNativeCaress\":" << s.interceptNativeCaress << ","
        << "\"interceptPetsAll\":" << s.interceptPetsAll << ","
        << "\"autoCareOnEnterHome\":" << s.autoCareOnEnterHome << ","
        << "\"onlyInHome\":" << s.onlyInHome
        << "}";
    return out.str();
}

class JsonHandle final {
public:
    JsonHandle(const CabbirdJsonServiceV1* json, CabbirdGenerationHandleV1 handle = {}) noexcept
        : json_(json), handle_(handle) {}
    JsonHandle(const JsonHandle&) = delete;
    JsonHandle& operator=(const JsonHandle&) = delete;
    ~JsonHandle() {
        if (json_ && json_->release && handle_.id != 0u) {
            static_cast<void>(json_->release(json_->user, handle_));
        }
    }
    [[nodiscard]] CabbirdGenerationHandleV1 Get() const noexcept { return handle_; }
    [[nodiscard]] explicit operator bool() const noexcept { return handle_.id != 0u; }

private:
    const CabbirdJsonServiceV1* json_{};
    CabbirdGenerationHandleV1 handle_{};
};

inline bool ParseSettings(const CabbirdJsonServiceV1* json, std::string_view document, Settings& out) noexcept {
    if (!json || json->struct_size < sizeof(CabbirdJsonServiceV1) || !json->parse || !json->release ||
        !json->kind || !json->object_find || !json->number_value) {
        return false;
    }
    CabbirdGenerationHandleV1 root_raw{};
    if (!cabbird::sdk::Succeeded(json->parse(json->user, cabbird::sdk::StringView(document), &root_raw))) {
        return false;
    }
    JsonHandle root(json, root_raw);
    std::uint32_t root_kind{};
    if (!cabbird::sdk::Succeeded(json->kind(json->user, root.Get(), &root_kind)) ||
        root_kind != CABBIRD_JSON_V1_OBJECT) {
        return false;
    }

    Settings loaded = out;
    const auto read_number = [&](std::string_view key, double& dest) -> bool {
        CabbirdGenerationHandleV1 child_raw{};
        if (!cabbird::sdk::Succeeded(
                json->object_find(json->user, root.Get(), cabbird::sdk::StringView(key), &child_raw))) {
            return false;
        }
        JsonHandle child(json, child_raw);
        std::uint32_t child_kind{};
        if (!cabbird::sdk::Succeeded(json->kind(json->user, child.Get(), &child_kind)) ||
            child_kind != CABBIRD_JSON_V1_NUMBER) {
            return false;
        }
        double value{};
        if (!cabbird::sdk::Succeeded(json->number_value(json->user, child.Get(), &value)) ||
            !std::isfinite(value)) {
            return false;
        }
        dest = value;
        return true;
    };

    const auto read_toggle = [&](std::string_view key, int& dest) {
        double v{};
        if (read_number(key, v)) dest = (v >= 0.5) ? 1 : 0;
    };

    double num{};
    read_toggle("enabled", loaded.enabled);
    if (read_number("careKey", num) && num >= 0.0 && num <= 254.0) {
        loaded.careKey = static_cast<std::uint32_t>(std::llround(num));
    }
    read_toggle("includeHomeStationed", loaded.includeHomeStationed);
    read_toggle("includeFormationPets", loaded.includeFormationPets);
    read_toggle("includeShowPets", loaded.includeShowPets);
    read_toggle("includeAllOwnedPets", loaded.includeAllOwnedPets);
    read_toggle("petUntilDailyCap", loaded.petUntilDailyCap);
    read_toggle("skipMaxFavorLevel", loaded.skipMaxFavorLevel);
    read_toggle("skipCappedSameSpecies", loaded.skipCappedSameSpecies);
    read_toggle("recordCaressCount", loaded.recordCaressCount);
    read_toggle("showNativeHud", loaded.showNativeHud);
    read_toggle("interceptNativeCaress", loaded.interceptNativeCaress);
    read_toggle("interceptPetsAll", loaded.interceptPetsAll);
    read_toggle("autoCareOnEnterHome", loaded.autoCareOnEnterHome);
    read_toggle("onlyInHome", loaded.onlyInHome);

    Sanitize(loaded);
    out = loaded;
    return true;
}

class SettingsStore final {
public:
    void Bind(const CabbirdHostApiV1* host, Settings& settings) noexcept {
        Reset();
        const cabbird::sdk::Host services(host);
        const auto cfg = services.Query<CabbirdConfigServiceV1>(
            CABBIRD_CONFIG_SERVICE_V1_ID, CABBIRD_CONFIG_SERVICE_V1_VERSION);
        const auto json = services.Query<CabbirdJsonServiceV1>(
            CABBIRD_JSON_SERVICE_V1_ID, CABBIRD_JSON_SERVICE_V1_VERSION);
        if (!cfg || cfg->struct_size < sizeof(CabbirdConfigServiceV1) || !cfg->register_schema ||
            !cfg->unregister_schema || !cfg->read || !cfg->write_atomic) {
            return;
        }
        config_ = cfg.get();
        json_ = json.get();

        const auto schema = ConfigSchemaJson();
        const CabbirdByteSpanV1 schema_bytes{
            reinterpret_cast<const std::uint8_t*>(schema.data()), schema.size()};
        if (!cabbird::sdk::Succeeded(config_->register_schema(
                config_->user, cabbird::sdk::StringView(kConfigSchemaId), kConfigSchemaVersion,
                schema_bytes, &schema_handle_))) {
            config_ = nullptr;
            json_ = nullptr;
            schema_handle_ = {};
            return;
        }
        queue_.Bind(host, config_, kConfigSchemaId, kConfigSchemaVersion);

        std::vector<std::uint8_t> buffer(1024u);
        std::uint32_t stored_version{};
        std::size_t size = buffer.size();
        auto status = config_->read(config_->user, cabbird::sdk::StringView(kConfigSchemaId),
                                    &stored_version, {buffer.data(), buffer.size()}, &size);
        if (status.code == CABBIRD_STATUS_V1_BUFFER_TOO_SMALL && size > 0u && size <= 65536u) {
            buffer.resize(size);
            status = config_->read(config_->user, cabbird::sdk::StringView(kConfigSchemaId),
                                   &stored_version, {buffer.data(), buffer.size()}, &size);
        }
        if (cabbird::sdk::Succeeded(status) && size > 0u && size <= buffer.size()) {
            const std::string_view text(reinterpret_cast<const char*>(buffer.data()), size);
            static_cast<void>(ParseSettings(json_, text, settings));
        }
    }

    bool QueueSave(const Settings& settings) noexcept {
        if (!config_) return true;
        try {
            return queue_.Queue(SerializeSettings(settings));
        } catch (...) {
            return false;
        }
    }

    bool Stop() noexcept {
        bool ok = true;
        if (config_) {
            ok = queue_.Flush();
            if (schema_handle_.id != 0u && config_->unregister_schema) {
                const auto released = config_->unregister_schema(config_->user, schema_handle_);
                if (!cabbird::sdk::Succeeded(released) && released.code != CABBIRD_STATUS_V1_NOT_FOUND) {
                    ok = false;
                }
            }
        }
        Reset();
        return ok;
    }

private:
    void Reset() noexcept {
        queue_.Reset();
        config_ = nullptr;
        json_ = nullptr;
        schema_handle_ = {};
    }

    const CabbirdConfigServiceV1* config_{};
    const CabbirdJsonServiceV1* json_{};
    CabbirdGenerationHandleV1 schema_handle_{};
    cabbird::sdk::ConfigSaveQueue queue_;
};

} // namespace kibo_care
