#pragma once

// Azur Daily push notifications.
// Ported from Capture Notify (yinhua.capture-notify) by 银花 (Yinhua) and
// extended with world-discovery and confirmed-hatch events from the journal.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "push_smtp.hpp"
#include "push_http.hpp"

#include "cabbird/plugin_support/native_capture.hpp"
#include "cabbird/plugin_support/spatial.hpp"
#include "cabbird/plugin_support/xlua_values.hpp"
#include "cabbird/sdk/localization.hpp"
#include "cabbird/sdk/services/core.h"
#include "cabbird/sdk/services/plugin_state.h"
#include "cabbird/sdk/services/platform.h"
#include "cabbird/sdk/services/ui.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <vector>

namespace skd_push {

using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;
using cabbird::sdk::Localizer;
using cabbird::sdk::StringView;
using cabbird::sdk::Succeeded;
namespace native = cabbird::plugins::native;
namespace xlua = cabbird::plugins::xlua;

struct Settings {
    int enabled{};
    int notifySpecial{1};
    int notifyCapture{1};
    int notifyStall{1};
    int notifyFail{};
    int filterByRouteList{};
    int notifyDiscovery{1};
    int notifyHatch{1};

    // 1. SMTP Mail
    int smtpEnabled{};
    std::string smtpHost{"smtp.qq.com"};
    std::uint32_t smtpPort{465};
    std::string sender;
    std::string authCode;
    std::string recipient;

    // 2. ServerChan
    int serverChanEnabled{};
    std::string serverChanKey;

    // 3. PushPlus
    int pushPlusEnabled{};
    std::string pushPlusToken;
    std::string pushPlusTopic;

    // 4. Bark (iOS)
    int barkEnabled{};
    std::string barkUrl;
    std::string barkGroup{"CaptureNotify"};
    std::string barkSound;

    // 5. WeCom
    int weComEnabled{};
    std::string weComWebhook;

    // 6. DingTalk
    int dingTalkEnabled{};
    std::string dingTalkWebhook;

    // 7. Feishu
    int feishuEnabled{};
    std::string feishuWebhook;

    // 8. Discord
    int discordEnabled{};
    std::string discordWebhook;

    // 9. Telegram
    int telegramEnabled{};
    std::string telegramApi{"https://api.telegram.org"};
    std::string telegramToken;
    std::string telegramChatId;

    // 10. Custom Webhook
    int customEnabled{};
    std::string customWebhook;

    bool operator==(const Settings&) const = default;
};

NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(
    Settings,
    enabled, notifySpecial, notifyCapture, notifyStall, notifyFail, filterByRouteList,
    notifyDiscovery, notifyHatch,
    smtpEnabled, smtpHost, smtpPort, sender, authCode, recipient,
    serverChanEnabled, serverChanKey,
    pushPlusEnabled, pushPlusToken, pushPlusTopic,
    barkEnabled, barkUrl, barkGroup, barkSound,
    weComEnabled, weComWebhook,
    dingTalkEnabled, dingTalkWebhook,
    feishuEnabled, feishuWebhook,
    discordEnabled, discordWebhook,
    telegramEnabled, telegramApi, telegramToken, telegramChatId,
    customEnabled, customWebhook)

inline Json Schema() {
    const Json shortText{{"type", "string"}, {"maxLength", 255}};
    const Json longText{{"type", "string"}, {"maxLength", 511}};
    const Json portSchema{{"type", "integer"}, {"minimum", 1}, {"maximum", 65535}};
    return cabbird::plugins::ObjectSchema({
        {"enabled", cabbird::plugins::ToggleSchema()},
        {"notifySpecial", cabbird::plugins::ToggleSchema()},
        {"notifyCapture", cabbird::plugins::ToggleSchema()},
        {"notifyStall", cabbird::plugins::ToggleSchema()},
        {"notifyFail", cabbird::plugins::ToggleSchema()},
        {"filterByRouteList", cabbird::plugins::ToggleSchema()},
        {"notifyDiscovery", cabbird::plugins::ToggleSchema()},
        {"notifyHatch", cabbird::plugins::ToggleSchema()},
        {"smtpEnabled", cabbird::plugins::ToggleSchema()},
        {"smtpHost", shortText},
        {"smtpPort", portSchema},
        {"sender", shortText},
        {"authCode", shortText},
        {"recipient", shortText},
        {"serverChanEnabled", cabbird::plugins::ToggleSchema()},
        {"serverChanKey", longText},
        {"pushPlusEnabled", cabbird::plugins::ToggleSchema()},
        {"pushPlusToken", shortText},
        {"pushPlusTopic", shortText},
        {"barkEnabled", cabbird::plugins::ToggleSchema()},
        {"barkUrl", longText},
        {"barkGroup", shortText},
        {"barkSound", shortText},
        {"weComEnabled", cabbird::plugins::ToggleSchema()},
        {"weComWebhook", longText},
        {"dingTalkEnabled", cabbird::plugins::ToggleSchema()},
        {"dingTalkWebhook", longText},
        {"feishuEnabled", cabbird::plugins::ToggleSchema()},
        {"feishuWebhook", longText},
        {"discordEnabled", cabbird::plugins::ToggleSchema()},
        {"discordWebhook", longText},
        {"telegramEnabled", cabbird::plugins::ToggleSchema()},
        {"telegramApi", longText},
        {"telegramToken", shortText},
        {"telegramChatId", shortText},
        {"customEnabled", cabbird::plugins::ToggleSchema()},
        {"customWebhook", longText},
    });
}

inline bool Valid(const Settings& s) {
    using cabbird::plugins::Toggle;
    return Toggle(s.enabled) && Toggle(s.notifySpecial) && Toggle(s.notifyCapture) && Toggle(s.notifyStall) &&
           Toggle(s.notifyFail) && Toggle(s.filterByRouteList) && Toggle(s.notifyDiscovery) &&
           Toggle(s.notifyHatch) &&
           Toggle(s.smtpEnabled) && Toggle(s.serverChanEnabled) && Toggle(s.pushPlusEnabled) &&
           Toggle(s.barkEnabled) && Toggle(s.weComEnabled) && Toggle(s.dingTalkEnabled) &&
           Toggle(s.feishuEnabled) && Toggle(s.discordEnabled) && Toggle(s.telegramEnabled) &&
           Toggle(s.customEnabled) &&
           s.smtpPort >= 1 && s.smtpPort <= 65535 &&
           s.smtpHost.size() <= 255 && s.sender.size() <= 255 && s.authCode.size() <= 255 &&
           s.recipient.size() <= 255 && s.serverChanKey.size() <= 511 &&
           s.pushPlusToken.size() <= 255 && s.pushPlusTopic.size() <= 255 &&
           s.barkUrl.size() <= 511 && s.barkGroup.size() <= 255 && s.barkSound.size() <= 255 &&
           s.weComWebhook.size() <= 511 && s.dingTalkWebhook.size() <= 511 &&
           s.feishuWebhook.size() <= 511 && s.discordWebhook.size() <= 511 &&
           s.telegramApi.size() <= 511 && s.telegramToken.size() <= 255 && s.telegramChatId.size() <= 255 &&
           s.customWebhook.size() <= 511;
}

struct Outgoing {
    std::string text;
    bool test{};
    std::string targetChannel;
    std::optional<Settings> settingsSnapshot;
};

struct HistoryEntry {
    std::string stamp;
    bool ok{};
    std::string summary;
};

struct PetInfo {
    std::string name;
    Clock::time_point nameSeen{};
};

struct SpecialSighting {
    std::uint32_t petId{};
    int type{};
    Clock::time_point seen{};
    bool consumed{};
};

struct SpeciesMeta {
    std::uint32_t petId{};
    int familyId{};
    std::string zhName;
    std::string jaName;
};

struct RouteFilterState {
    bool configFound{};
    std::set<std::uint32_t> allowedPetIds;
    std::set<std::string> allowedNames;
    std::vector<std::string> displayNames;
};

inline std::filesystem::path Utf8Path(const std::string& value) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(value.data()), value.size()));
}

inline std::string PathUtf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

struct Service {
    Service() = default;
    ~Service() { StopWorkerOnly(); }
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    const Localizer* text{};
    const CabbirdCoreServiceV1* core{};
    const CabbirdIl2CppServiceV2* il2cpp{};
    const CabbirdUiServiceV1* ui{};
    cabbird::plugins::ConfigStore config;
    bool ready{};
    std::atomic_bool running{false};
    std::atomic_bool logFound{false};
    mutable std::mutex lock;
    Settings settings{};
    std::string lastSuccess, lastError, monitorError;
    std::deque<HistoryEntry> history;
    RouteFilterState routeFilter;

    std::filesystem::path logPath, statePath;
    std::filesystem::path routeConfigPath, routeConfigFallbackPath, routeSpeciesTsvPath;
    std::filesystem::path captureNotifyConfigPath;

    std::unordered_map<std::uint32_t, SpeciesMeta> speciesById;
    std::unordered_map<std::string, std::vector<std::uint32_t>> speciesByName;
    std::unordered_map<int, std::vector<std::uint32_t>> speciesByFamily;
    Clock::time_point nextRouteSync{};
    std::filesystem::file_time_type lastRouteMtime{};
    bool hasRouteMtime{};

    // Log monitor (Update thread only)
    std::uint64_t logOffset{};
    long long logSeq{-1};
    std::string logSession;
    std::string logPartial;
    bool logBaseline{};
    Clock::time_point nextLogPoll{};

    // Stall watchdog
    static constexpr auto kStallTimeout = std::chrono::minutes(30);
    bool stallArmed{};
    bool stallAlertSent{};
    Clock::time_point lastKillActivity{};

    // Runtime scan (Game callback only)
    native::Cache cache;
    std::map<std::uint32_t, PetInfo> pets;
    std::map<std::pair<std::uint32_t, std::uint64_t>, SpecialSighting> specials;
    std::unordered_map<std::uint32_t, int> dex;
    bool dexBaseline{};
    std::size_t entityCursor{};
    int pollTick{};
    Clock::time_point nextMonitor{};

    // Sender thread
    static constexpr std::size_t kMaxQueueSize = 64;
    std::mutex queueLock;
    std::condition_variable queueCv;
    std::deque<Outgoing> queue;
    std::atomic_bool stopWorker{false};
    capture_notify::smtp::CancelToken smtpCancel;
    capture_notify::http::CancelToken httpCancel;
    std::thread worker;

    // UI thread state (Draw only)
    bool drawInit{};
    Settings drawSettings;
    std::array<bool, 10> expanded{true, false, false, false, false, false, false, false, false, false};
    std::array<char, 256> bufSmtpHost{}, bufSender{}, bufAuth{}, bufRecipient{};
    std::array<char, 512> bufServerChanKey{};
    std::array<char, 256> bufPushPlusToken{}, bufPushPlusTopic{};
    std::array<char, 512> bufBarkUrl{};
    std::array<char, 256> bufBarkGroup{}, bufBarkSound{};
    std::array<char, 512> bufWeCom{}, bufDingTalk{}, bufFeishu{}, bufDiscord{};
    std::array<char, 512> bufTgApi{};
    std::array<char, 256> bufTgToken{}, bufTgChatId{};
    std::array<char, 512> bufCustom{};

    std::string Tr(std::string_view key, std::string_view fallback) const {
        return text ? text->Text(key, fallback) : std::string(fallback);
    }
    std::string Fmt(std::string_view key, std::string_view fallback,
                    std::span<const std::string_view> args) const {
        return text ? text->Format(key, fallback, args) : std::string(fallback);
    }

    void Log(std::uint32_t level, const std::string& message) const {
        try {
            if (core && core->log)
                core->log(core->user, level, StringView(message));
        } catch (...) {}
    }

    std::string ChannelName(std::string_view ch) const {
        if (ch == "smtp") return Tr("push.channel.smtp.short", "SMTP Mail");
        if (ch == "serverchan") return Tr("push.channel.serverchan.short", "ServerChan");
        if (ch == "pushplus") return Tr("push.channel.pushplus.short", "PushPlus");
        if (ch == "bark") return Tr("push.channel.bark.short", "Bark");
        if (ch == "wecom") return Tr("push.channel.wecom.short", "WeCom");
        if (ch == "dingtalk") return Tr("push.channel.dingtalk.short", "DingTalk");
        if (ch == "feishu") return Tr("push.channel.feishu.short", "Feishu");
        if (ch == "discord") return Tr("push.channel.discord.short", "Discord");
        if (ch == "telegram") return Tr("push.channel.telegram.short", "Telegram");
        if (ch == "custom") return Tr("push.channel.custom.short", "Custom Webhook");
        return std::string(ch);
    }

    std::vector<std::string> EnabledChannelNames(const Settings& s) const {
        std::vector<std::string> names;
        if (s.smtpEnabled) names.push_back(ChannelName("smtp"));
        if (s.serverChanEnabled) names.push_back(ChannelName("serverchan"));
        if (s.pushPlusEnabled) names.push_back(ChannelName("pushplus"));
        if (s.barkEnabled) names.push_back(ChannelName("bark"));
        if (s.weComEnabled) names.push_back(ChannelName("wecom"));
        if (s.dingTalkEnabled) names.push_back(ChannelName("dingtalk"));
        if (s.feishuEnabled) names.push_back(ChannelName("feishu"));
        if (s.discordEnabled) names.push_back(ChannelName("discord"));
        if (s.telegramEnabled) names.push_back(ChannelName("telegram"));
        if (s.customEnabled) names.push_back(ChannelName("custom"));
        return names;
    }

    static std::string JoinNames(const std::vector<std::string>& items, std::string_view sep) {
        std::string out;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (i > 0) out += sep;
            out += items[i];
        }
        return out;
    }

    void SaveSettings(const Settings& s) {
        if (!ready || !Valid(s)) return;
        std::scoped_lock guard(lock);
        if (!(settings == s)) {
            settings = s;
            if (!config.Queue(Json(settings)))
                Log(CABBIRD_CORE_LOG_LEVEL_V1_ERROR, Tr("push.log.save_failed", "Azur Daily push: failed to save settings"));
        }
    }

    CabbirdStatusV1 Init(const CabbirdHostApiV1* host, const std::filesystem::path& root,
                         const std::filesystem::path& stateDir, const Localizer* localizer,
                         const CabbirdCoreServiceV1* coreService, const CabbirdIl2CppServiceV2* il2cppService,
                         const CabbirdUiServiceV1* uiService) {
        text = localizer;
        core = coreService;
        il2cpp = il2cppService;
        ui = uiService;
        if (!root.empty()) {
            logPath = root / "logs" / "cabbird-runtime.jsonl";
            routeConfigPath = root / "config" / "plugins" / "sakuya.route-capture" / "config-route-capture-settings.json";
            routeConfigFallbackPath = root / "config" / "plugins" / "azur.route-capture" / "config-route-capture-settings.json";
            routeSpeciesTsvPath = root / "plugins" / "RouteCapture" / "assets" / "data" / "kibo_points.tsv";
            captureNotifyConfigPath = root / "config" / "plugins" / "yinhua.capture-notify" /
                                      "config-capture-notify-settings.json";
        }
        if (!stateDir.empty()) {
            std::error_code ec;
            std::filesystem::create_directories(stateDir, ec);
            statePath = stateDir / "push-state.json";
        }
        LoadSpeciesTable();
        SyncRouteFilter(true);
        const auto status = config.Bind(host, "push", Schema());
        if (!Succeeded(status)) return status;
        bool loaded = false;
        try {
            if (auto saved = config.Read()) {
                auto candidate = saved->get<Settings>();
                if (!saved->contains("smtpEnabled") && !candidate.sender.empty() && !candidate.authCode.empty())
                    candidate.smtpEnabled = 1;
                Normalize(candidate);
                if (Valid(candidate)) {
                    settings = std::move(candidate);
                    loaded = true;
                }
            }
        } catch (...) {}
        if (!loaded && !captureNotifyConfigPath.empty()) {
            try {
                std::ifstream in(captureNotifyConfigPath, std::ios::binary);
                if (in) {
                    const Json rootDoc = Json::parse(in);
                    const Json& data = rootDoc.is_object() && rootDoc.contains("data") &&
                                       rootDoc["data"].is_object() ? rootDoc["data"] : rootDoc;
                    auto candidate = data.get<Settings>();
                    Normalize(candidate);
                    if (Valid(candidate)) {
                        settings = std::move(candidate);
                        loaded = true;
                        static_cast<void>(config.Queue(Json(settings)));
                    }
                }
            } catch (...) {}
        }
        LoadLogState();
        ready = true;
        return cabbird::sdk::Ok();
    }

    static void Normalize(Settings& s) {
        if (s.smtpHost.empty()) s.smtpHost = "smtp.qq.com";
        if (s.smtpPort < 1 || s.smtpPort > 65535) s.smtpPort = 465;
        if (s.telegramApi.empty()) s.telegramApi = "https://api.telegram.org";
    }

    // -----------------------------------------------------------------------
    // Species table and Route Capture target filter
    // -----------------------------------------------------------------------
    static std::string Trim(std::string value) {
        auto notSpace = [](unsigned char ch) { return !std::isspace(ch); };
        value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
        value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
        return value;
    }

    void LoadSpeciesTable() {
        speciesById.clear();
        speciesByName.clear();
        speciesByFamily.clear();
        std::error_code ec;
        if (routeSpeciesTsvPath.empty() || !std::filesystem::exists(routeSpeciesTsvPath, ec)) return;
        std::ifstream in(routeSpeciesTsvPath, std::ios::binary);
        if (!in) return;
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;
            std::vector<std::string> cols;
            std::size_t start = 0;
            while (start <= line.size()) {
                const auto tab = line.find('\t', start);
                if (tab == std::string::npos) {
                    cols.push_back(line.substr(start));
                    break;
                }
                cols.push_back(line.substr(start, tab - start));
                start = tab + 1;
            }
            // Columns: scene, kind, x, y, z, spawnerId, petId, elements, zhName, jaName, familyId
            if (cols.size() < 11) continue;
            try {
                const auto petId = static_cast<std::uint32_t>(std::stoul(cols[6]));
                const int familyId = std::stoi(cols[10]);
                if (petId == 0 || speciesById.contains(petId)) continue;
                SpeciesMeta meta{petId, familyId, Trim(cols[8]), Trim(cols[9])};
                if (!meta.zhName.empty()) speciesByName[meta.zhName].push_back(petId);
                if (!meta.jaName.empty()) speciesByName[meta.jaName].push_back(petId);
                if (familyId > 0) speciesByFamily[familyId].push_back(petId);
                speciesById.emplace(petId, std::move(meta));
            } catch (...) {}
        }
    }

    void SyncRouteFilter(bool force = false) {
        std::error_code ec;
        std::filesystem::path cfgPath;
        if (!routeConfigPath.empty() && std::filesystem::exists(routeConfigPath, ec)) {
            cfgPath = routeConfigPath;
        } else if (!routeConfigFallbackPath.empty() && std::filesystem::exists(routeConfigFallbackPath, ec)) {
            cfgPath = routeConfigFallbackPath;
        } else {
            std::scoped_lock guard(lock);
            routeFilter = {};
            hasRouteMtime = false;
            return;
        }
        const auto mtime = std::filesystem::last_write_time(cfgPath, ec);
        if (!force && !ec && hasRouteMtime && mtime == lastRouteMtime) return;
        try {
            std::ifstream in(cfgPath, std::ios::binary);
            if (!in) return;
            const Json root = Json::parse(in);
            const Json& data = (root.is_object() && root.contains("data") && root["data"].is_object()) ? root["data"] : root;
            RouteFilterState next;
            next.configFound = true;
            std::set<std::string> seenDisplay;

            auto addPetId = [&](std::uint32_t pid) {
                if (pid == 0) return;
                next.allowedPetIds.insert(pid);
                if (auto it = speciesById.find(pid); it != speciesById.end()) {
                    if (!it->second.zhName.empty()) {
                        next.allowedNames.insert(it->second.zhName);
                        if (seenDisplay.insert(it->second.zhName).second) next.displayNames.push_back(it->second.zhName);
                    }
                    if (!it->second.jaName.empty()) {
                        next.allowedNames.insert(it->second.jaName);
                        if (it->second.zhName.empty() && seenDisplay.insert(it->second.jaName).second)
                            next.displayNames.push_back(it->second.jaName);
                    }
                }
            };
            auto addName = [&](const std::string& raw) {
                const std::string name = Trim(raw);
                if (name.empty()) return;
                next.allowedNames.insert(name);
                if (auto it = speciesByName.find(name); it != speciesByName.end()) {
                    for (std::uint32_t pid : it->second) addPetId(pid);
                } else if (seenDisplay.insert(name).second) {
                    next.displayNames.push_back(name);
                }
            };

            bool hasExplicitList = false;
            for (const char* key : {"targets", "killTargets"}) {
                if (data.contains(key) && data[key].is_array()) {
                    for (const auto& item : data[key]) {
                        if (item.is_string()) {
                            const std::string val = Trim(item.get<std::string>());
                            if (!val.empty()) {
                                hasExplicitList = true;
                                addName(val);
                            }
                        }
                    }
                }
            }
            if (!hasExplicitList) {
                if (data.contains("routeFamilies") && data["routeFamilies"].is_array()) {
                    for (const auto& fid : data["routeFamilies"]) {
                        if (fid.is_number_integer()) {
                            if (auto it = speciesByFamily.find(fid.get<int>()); it != speciesByFamily.end()) {
                                for (std::uint32_t pid : it->second) addPetId(pid);
                            }
                        }
                    }
                }
                if (data.contains("routeFamily") && data["routeFamily"].is_number_integer()) {
                    const int fid = data["routeFamily"].get<int>();
                    if (fid > 0) {
                        if (auto it = speciesByFamily.find(fid); it != speciesByFamily.end()) {
                            for (std::uint32_t pid : it->second) addPetId(pid);
                        }
                    }
                }
            }
            if (!ec) {
                lastRouteMtime = mtime;
                hasRouteMtime = true;
            }
            std::scoped_lock guard(lock);
            routeFilter = std::move(next);
        } catch (...) {}
    }

    bool MatchesRouteList(std::uint32_t petId, const std::string& name) const {
        std::scoped_lock guard(lock);
        const auto& rf = routeFilter;
        if (petId > 0 && rf.allowedPetIds.contains(petId)) return true;
        const std::string trimmed = Trim(name);
        if (!trimmed.empty() && rf.allowedNames.contains(trimmed)) return true;
        return false;
    }

    // -----------------------------------------------------------------------
    // Log monitor: Route Capture records and failures
    // -----------------------------------------------------------------------
    void ResetStallWatchdog(Clock::time_point now) {
        std::scoped_lock guard(lock);
        stallArmed = true;
        stallAlertSent = false;
        lastKillActivity = now;
    }

    static bool IsRouteCaptureTimestampedLog(const std::string& message) {
        static constexpr std::string_view kPrefix = "RouteCapture: ";
        if (message.size() < kPrefix.size() + 9 || message.compare(0, kPrefix.size(), kPrefix) != 0) return false;
        const auto d = [&](std::size_t off) {
            const unsigned char ch = static_cast<unsigned char>(message[kPrefix.size() + off]);
            return ch >= '0' && ch <= '9';
        };
        return d(0) && d(1) && message[kPrefix.size() + 2] == ':' &&
               d(3) && d(4) && message[kPrefix.size() + 5] == ':' &&
               d(6) && d(7) && message[kPrefix.size() + 8] == ' ';
    }

    static bool IsRouteCaptureStopLog(const std::string& message) {
        static constexpr const char* kStoppedZh = "\xE5\xB7\xB2\xE5\x81\x9C\xE6\xAD\xA2";
        return message.find(kStoppedZh) != std::string::npos || message.find("stopped") != std::string::npos;
    }

    void HandleLogLine(const Json& entry, const Settings& s) {
        if (!s.enabled || !entry.is_object()) return;
        const auto pidIt = entry.find("plugin_id");
        if (pidIt == entry.end() || !pidIt->is_string() ||
            pidIt->get_ref<const std::string&>() != "sakuya.route-capture") return;
        const auto messageIt = entry.find("message");
        if (messageIt == entry.end() || !messageIt->is_string()) return;
        const std::string& message = messageIt->get_ref<const std::string&>();
        const auto now = Clock::now();
        if (IsRouteCaptureTimestampedLog(message)) {
            if (IsRouteCaptureStopLog(message)) {
                std::scoped_lock guard(lock);
                stallArmed = false;
                stallAlertSent = false;
            } else {
                bool armed{};
                { std::scoped_lock guard(lock); armed = stallArmed; }
                if (!armed) ResetStallWatchdog(now);
            }
        }
        static constexpr const char* kKilledZhCn = "\xE5\xB7\xB2\xE5\x87\xBB\xE6\x9D\x80\xEF\xBC\x9A";
        static constexpr const char* kKilledZhTw = "\xE5\xB7\xB2\xE6\x93\x8A\xE6\xAE\xBA\xEF\xBC\x9A";
        static constexpr const char* kSpecialZhCn = "\xE8\xAE\xB0\xE5\xBD\x95\xE7\x89\xB9\xE6\xAE\x8A\xE4\xB8\xAA\xE4\xBD\x93\xEF\xBC\x9A";
        static constexpr const char* kSpecialZhTw = "\xE8\xA8\x98\xE9\x8C\x84\xE7\x89\xB9\xE6\xAE\x8A\xE5\x80\x8B\xE9\xAB\x94\xEF\xBC\x9A";
        static constexpr const char* kFailZhCn = "\xE6\x8D\x95\xE6\x8D\x89\xE5\xA4\xB1\xE8\xB4\xA5\xEF\xBC\x9A";
        static constexpr const char* kFailZhTw = "\xE6\x8D\x95\xE6\x8D\x89\xE5\xA4\xB1\xE6\x95\x97\xEF\xBC\x9A";
        if (message.find(kKilledZhCn) != std::string::npos ||
            message.find(kKilledZhTw) != std::string::npos ||
            message.find("Killed:") != std::string::npos) {
            ResetStallWatchdog(now);
            return;
        }
        std::string name, detail;
        if (ExtractMarked(message, kSpecialZhCn, name, detail) ||
            ExtractMarked(message, kSpecialZhTw, name, detail) ||
            ExtractMarked(message, "Recorded special:", name, detail)) {
            if (s.notifySpecial) {
                if (s.filterByRouteList && !MatchesRouteList(0, name)) return;
                std::string_view args[]{detail, name};
                EnqueueFresh(Fmt("push.found", "Found {0}{1}", args));
            }
            return;
        }
        if (ExtractMarked(message, kFailZhCn, name, detail) ||
            ExtractMarked(message, kFailZhTw, name, detail) ||
            ExtractMarked(message, "Capture failed:", name, detail)) {
            if (s.notifyFail) {
                if (s.filterByRouteList && !MatchesRouteList(0, name)) return;
                if (detail.empty()) {
                    std::string_view args[]{name};
                    EnqueueFresh(Fmt("push.failed", "Capture failed {0}", args));
                } else {
                    std::string_view args[]{name, detail};
                    EnqueueFresh(Fmt("push.failed_detail", "Capture failed {0} ({1})", args));
                }
            }
        }
    }

    static bool ExtractMarked(const std::string& message, const std::string& marker,
                              std::string& name, std::string& detail) {
        const auto pos = message.find(marker);
        if (pos == std::string::npos) return false;
        std::string rest = message.substr(pos + marker.size());
        while (!rest.empty() && (rest.back() == '\r' || rest.back() == '\n' || rest.back() == ' ')) rest.pop_back();
        const std::string openFull = "\xEF\xBC\x88";
        const std::string closeFull = "\xEF\xBC\x89";
        auto open = rest.rfind(openFull);
        auto close = rest.rfind(closeFull);
        if (open != std::string::npos && close != std::string::npos && close > open) {
            name = Trim(rest.substr(0, open));
            detail = Trim(rest.substr(open + openFull.size(), close - open - openFull.size()));
        } else {
            open = rest.rfind('(');
            close = rest.rfind(')');
            if (open != std::string::npos && close != std::string::npos && close > open) {
                name = Trim(rest.substr(0, open));
                detail = Trim(rest.substr(open + 1, close - open - 1));
            } else {
                name = Trim(rest);
                detail.clear();
            }
        }
        return !name.empty();
    }

    void SaveLogState() const {
        if (statePath.empty()) return;
        try {
            const Json state{{"offset", logOffset}, {"seq", logSeq}, {"session", logSession}};
            std::ofstream out(statePath, std::ios::binary | std::ios::trunc);
            if (out) out << state.dump();
        } catch (...) {}
    }

    void LoadLogState() {
        if (statePath.empty()) return;
        try {
            std::ifstream in(statePath, std::ios::binary);
            if (!in) return;
            const Json state = Json::parse(in);
            if (!state.is_object()) return;
            logOffset = state.value("offset", std::uint64_t{0});
            logSeq = state.value("seq", -1LL);
            logSession = state.value("session", std::string{});
            logBaseline = true;
        } catch (...) {
            logBaseline = false;
        }
    }

    void PollLog(const Settings& s) {
        try {
            std::error_code ec;
            const auto size = std::filesystem::file_size(logPath, ec);
            if (ec) {
                logFound.store(false, std::memory_order_relaxed);
                return;
            }
            logFound.store(true, std::memory_order_relaxed);
            if (size < logOffset) {
                logOffset = size;
                logSeq = -1;
                logSession.clear();
                logPartial.clear();
            }
            if (!logBaseline) {
                logBaseline = true;
                logOffset = size;
                logSession.clear();
                logPartial.clear();
                SaveLogState();
                return;
            }
            if (size <= logOffset) return;
            const auto remaining = size - logOffset;
            const std::size_t toRead = static_cast<std::size_t>(std::min<std::uint64_t>(remaining, 4u << 20));
            std::ifstream in(logPath, std::ios::binary);
            if (!in) return;
            in.seekg(static_cast<std::streamoff>(logOffset));
            std::string chunk(toRead, '\0');
            in.read(chunk.data(), static_cast<std::streamsize>(toRead));
            chunk.resize(static_cast<std::size_t>(in.gcount()));
            if (chunk.empty()) return;
            logOffset += chunk.size();
            std::string data = std::move(logPartial);
            logPartial.clear();
            data.append(chunk);
            std::size_t start = 0;
            while (start < data.size()) {
                const auto end = data.find('\n', start);
                if (end == std::string::npos) break;
                std::string line = data.substr(start, end - start);
                start = end + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.empty()) continue;
                try {
                    const auto entry = Json::parse(line);
                    std::string session;
                    if (entry.contains("session_id") && entry["session_id"].is_string())
                        session = entry["session_id"].get<std::string>();
                    long long seq = -1;
                    if (entry.contains("sequence") && entry["sequence"].is_number())
                        seq = entry["sequence"].get<long long>();
                    if (!session.empty()) {
                        if (session != logSession) {
                            logSession = session;
                            logSeq = -1;
                        }
                    } else if (seq >= 0 && seq < logSeq) {
                        logSeq = -1;
                    }
                    if (seq >= 0) {
                        if (seq <= logSeq) continue;
                        logSeq = seq;
                    }
                    HandleLogLine(entry, s);
                } catch (...) {}
            }
            if (start < data.size()) {
                std::string tail = data.substr(start);
                if (tail.size() > 65536) tail.clear();
                logPartial = std::move(tail);
            }
        } catch (...) {}
    }

    // -----------------------------------------------------------------------
    // Read-only game monitor for Route Capture events
    // -----------------------------------------------------------------------
    void ScanEntities(native::Runtime& r, Clock::time_point now) {
        try {
            auto* list = r.Invoke(r.Method(native::kCaptureEntities, "GetAllMonsters",
                "System.Collections.Generic.List<Lens.Gameplay.Modules.BigWorld.EntityHandle>", {}, true));
            if (!list) return;
            auto* cls = r.Api().v1.il2cpp_object_get_class(list);
            const int count = r.Value<int>(r.Invoke(r.Method(cls, "get_Count", "System.Int32"), list));
            if (count <= 0) return;
            const std::size_t total = static_cast<std::size_t>(count);
            if (entityCursor >= total) entityCursor = 0;
            const std::size_t batch = (std::min)(total, std::size_t{180});
            for (std::size_t step = 0; step < batch; ++step) {
                int index = static_cast<int>((entityCursor + step) % total);
                try {
                    auto* handle = r.Invoke(r.Method(cls, "get_Item", native::kCaptureHandle, {"System.Int32"}), list,
                        {&index});
                    if (!handle) continue;
                    const auto creature = native::ReadCaptureCreature(r, handle);
                    if (!creature || creature->petId <= 0) continue;
                    auto& info = pets[static_cast<std::uint32_t>(creature->petId)];
                    if (!creature->name.empty()) {
                        info.name = creature->name;
                        info.nameSeen = now;
                    }
                    if (creature->specialType > 0 && creature->uuid != 0) {
                        const auto key = std::make_pair(static_cast<std::uint32_t>(creature->petId), creature->uuid);
                        auto& sighting = specials[key];
                        sighting.petId = static_cast<std::uint32_t>(creature->petId);
                        if (!sighting.consumed) sighting.type = creature->specialType;
                        sighting.seen = now;
                    }
                } catch (...) {}
            }
            entityCursor = (entityCursor + batch) % total;
            if (pets.size() > 3000) {
                const auto cutoff = std::chrono::seconds(900);
                for (auto it = pets.begin(); it != pets.end();) {
                    if (now - it->second.nameSeen > cutoff) it = pets.erase(it);
                    else ++it;
                }
            }
            if (specials.size() > 3000) {
                const auto cutoff = std::chrono::seconds(900);
                for (auto it = specials.begin(); it != specials.end();) {
                    if (now - it->second.seen > cutoff) it = specials.erase(it);
                    else ++it;
                }
            }
        } catch (...) {}
    }

    std::string SpecialLabel(int type) const {
        switch (type) {
            case 1: return Tr("push.rarity.color", "Color ");
            case 2: return Tr("push.rarity.flash", "Flash ");
            case 3: return Tr("push.rarity.flash_color", "Flash Color ");
            case 4: return Tr("push.rarity.star", "Star ");
            case 5: return Tr("push.rarity.flash_star", "Flash Star ");
            default: return {};
        }
    }

    void ReadDex(native::Runtime& r, const Settings& s, Clock::time_point now) {
        xlua::Values v(r);
        auto* store = v.GetGlobal("L_CatalogStore");
        if (!store) throw std::runtime_error("L_CatalogStore is unavailable");
        auto* data = v.Get(store, "data");
        if (!data) data = v.Get(store, "m_data");
        if (!data && v.IsFunction(v.Get(store, "getData"))) {
            auto values = v.CallMethod(store, "getData");
            if (!values.empty()) data = values.front();
        }
        if (!data) throw std::runtime_error("L_CatalogStore data is unavailable");
        auto* map = v.Get(data, "petCatalog");
        if (!map) throw std::runtime_error("petCatalog is unavailable");

        std::unordered_map<std::uint32_t, int> next;
        for (auto* key : v.Keys(map)) {
            try {
                std::uint64_t pet = 0;
                try {
                    pet = v.Integer(key);
                } catch (...) {
                    const auto textValue = v.Text(key, "");
                    if (textValue.empty()) continue;
                    pet = std::stoull(textValue);
                }
                if (pet == 0 || pet > 0x7fffffffULL) continue;
                auto* entry = v.Get(map, key);
                if (!entry) continue;
                if (v.IsTable(entry)) {
                    auto* count = v.Get(entry, "obtainCount");
                    if (!count) count = v.Get(entry, "obtain_count");
                    if (!count) continue;
                    entry = count;
                }
                const auto count = v.Integer(entry);
                if (count <= 0x7fffffffULL) next[static_cast<std::uint32_t>(pet)] = static_cast<int>(count);
            } catch (...) {}
        }
        if (next.empty()) throw std::runtime_error("petCatalog is empty");

        if (!dexBaseline) {
            dex = std::move(next);
            dexBaseline = true;
            return;
        }
        for (const auto& [pet, count] : next) {
            const auto found = dex.find(pet);
            const int previous = found == dex.end() ? 0 : found->second;
            if (count <= previous) continue;
            ResetStallWatchdog(now);
            if (!s.enabled || !s.notifyCapture) continue;
            std::string name = "#" + std::to_string(pet);
            std::string kind;
            auto pit = pets.find(pet);
            if (pit != pets.end() && !pit->second.name.empty() && now - pit->second.nameSeen < std::chrono::seconds(900))
                name = pit->second.name;
            SpecialSighting* chosen = nullptr;
            for (auto& [key, sighting] : specials) {
                if (sighting.petId != pet || sighting.consumed) continue;
                if (now - sighting.seen > std::chrono::seconds(120)) continue;
                if (!chosen || sighting.seen > chosen->seen) chosen = &sighting;
            }
            if (chosen) {
                kind = SpecialLabel(chosen->type);
                if (kind.empty()) {
                    const auto idText = std::to_string(chosen->type);
                    std::string_view args[]{idText};
                    kind = Fmt("push.rarity.unknown", "Special({0}) ", args);
                }
                chosen->consumed = true;
            }
            if (kind.empty()) continue;
            if (s.filterByRouteList && !MatchesRouteList(pet, name)) continue;
            std::string_view args[]{kind, name};
            EnqueueFresh(Fmt("push.caught", "Caught {0}{1}", args));
        }
        dex.swap(next);
    }

    static CabbirdStatusV1 CABBIRD_CALL GameTick(void* raw, const CabbirdIl2CppApiV2* api) noexcept {
        auto& s = *static_cast<Service*>(raw);
        try {
            if (!api || api->struct_size < sizeof(*api) || api->api_version != 2)
                return {CABBIRD_STATUS_V1_UNAVAILABLE, 0u, {nullptr, 0u}};
            Settings snapshot;
            {
                std::scoped_lock guard(s.lock);
                snapshot = s.settings;
            }
            const auto now = Clock::now();
            native::Runtime r(*api, &s.cache);
            ++s.pollTick;
            s.ScanEntities(r, now);
            if (!s.dexBaseline || (s.pollTick % 2) == 0) s.ReadDex(r, snapshot, now);
            {
                std::scoped_lock guard(s.lock);
                s.monitorError.clear();
            }
            return cabbird::sdk::Ok();
        } catch (const std::exception& error) {
            std::scoped_lock guard(s.lock);
            s.monitorError = error.what();
            return {CABBIRD_STATUS_V1_UNAVAILABLE, 0u, {nullptr, 0u}};
        } catch (...) {
            std::scoped_lock guard(s.lock);
            s.monitorError = s.Tr("push.error.dex_read", "Failed to read bestiary");
            return {CABBIRD_STATUS_V1_FAILED, 0u, {nullptr, 0u}};
        }
    }

    // -----------------------------------------------------------------------
    // Azur Daily native events: world discovery and confirmed hatches
    // -----------------------------------------------------------------------
    void NotifyDiscovery(const std::string& name, const std::string& type, bool boss) {
        if (!ready) return;
        {
            std::scoped_lock guard(lock);
            if (!settings.enabled || !settings.notifyDiscovery) return;
        }
        std::string_view args[]{name, type};
        if (boss) EnqueueFresh(Fmt("push.discovery_boss", "Boss special Kibo spotted: {0} ({1})", args));
        else EnqueueFresh(Fmt("push.discovery", "Special Kibo spotted: {0} ({1})", args));
    }

    void NotifyHatch(const std::string& name, const std::string& type) {
        if (!ready) return;
        {
            std::scoped_lock guard(lock);
            if (!settings.enabled || !settings.notifyHatch) return;
        }
        std::string_view args[]{name, type};
        EnqueueFresh(Fmt("push.hatch", "Special Kibo hatched: {0} ({1})", args));
    }

    // -----------------------------------------------------------------------
    // Background sender
    // -----------------------------------------------------------------------
    std::string ClockText() const {
        const std::time_t now = std::time(nullptr);
        std::tm tmVal{};
        char buf[16]{};
        if (localtime_s(&tmVal, &now) == 0)
            std::snprintf(buf, sizeof buf, "%02d:%02d:%02d", tmVal.tm_hour, tmVal.tm_min, tmVal.tm_sec);
        return buf;
    }

    void RecordHistory(const std::string& stamp, bool ok, const std::string& summary,
                       const std::string& errorText) {
        std::scoped_lock guard(lock);
        if (ok) {
            lastSuccess = stamp + " " + summary;
            if (errorText.empty()) lastError.clear();
            else lastError = errorText;
        } else {
            lastError = errorText;
        }
        history.push_front(HistoryEntry{stamp, ok, ok ? summary : errorText});
        while (history.size() > 8) history.pop_back();
    }

    bool SendOneChannel(const Settings& s, const std::string& ch, const std::string& title,
                        const std::string& body, std::string& labelOut, std::string& error) {
        labelOut = ChannelName(ch);
        if (ch == "smtp") {
            const std::string sender = Trim(s.sender);
            const std::string auth = Trim(s.authCode);
            const std::string recipient = Trim(s.recipient);
            if (sender.empty() || auth.empty()) {
                error = Tr("push.error.smtp_missing", "Sender or authorization code is empty");
                return false;
            }
            capture_notify::smtp::Mail mail;
            mail.host = Trim(s.smtpHost).empty() ? "smtp.qq.com" : Trim(s.smtpHost);
            mail.port = static_cast<std::uint16_t>(s.smtpPort >= 1 && s.smtpPort <= 65535 ? s.smtpPort : 465);
            mail.user = sender;
            mail.password = auth;
            mail.from = sender;
            mail.to = recipient.empty() ? sender : recipient;
            mail.subject = title;
            mail.body = body;
            return capture_notify::smtp::SendMail(mail, error, &smtpCancel);
        }
        if (ch == "serverchan") {
            const std::string key = Trim(s.serverChanKey);
            if (key.empty()) {
                error = Tr("push.error.key_missing", "SendKey is empty");
                return false;
            }
            return capture_notify::http::SendServerChan(key, title, body, error, &httpCancel);
        }
        if (ch == "pushplus") {
            const std::string token = Trim(s.pushPlusToken);
            if (token.empty()) {
                error = Tr("push.error.token_missing", "Token is empty");
                return false;
            }
            return capture_notify::http::SendPushPlus(token, Trim(s.pushPlusTopic), title, body, error,
                "https://www.pushplus.plus/send", &httpCancel);
        }
        if (ch == "bark") {
            const std::string url = Trim(s.barkUrl);
            if (url.empty()) {
                error = Tr("push.error.bark_missing", "Bark URL or device key is empty");
                return false;
            }
            return capture_notify::http::SendBark(url, Trim(s.barkGroup), Trim(s.barkSound), title, body, error, &httpCancel);
        }
        if (ch == "wecom") {
            const std::string url = Trim(s.weComWebhook);
            if (url.empty()) {
                error = Tr("push.error.webhook_missing", "Webhook URL is empty");
                return false;
            }
            return capture_notify::http::SendWeCom(url, title, body, error, &httpCancel);
        }
        if (ch == "dingtalk") {
            const std::string url = Trim(s.dingTalkWebhook);
            if (url.empty()) {
                error = Tr("push.error.webhook_missing", "Webhook URL is empty");
                return false;
            }
            return capture_notify::http::SendDingTalk(url, title, body, error, &httpCancel);
        }
        if (ch == "feishu") {
            const std::string url = Trim(s.feishuWebhook);
            if (url.empty()) {
                error = Tr("push.error.webhook_missing", "Webhook URL is empty");
                return false;
            }
            return capture_notify::http::SendFeishu(url, title, body, error, &httpCancel);
        }
        if (ch == "discord") {
            const std::string url = Trim(s.discordWebhook);
            if (url.empty()) {
                error = Tr("push.error.webhook_missing", "Webhook URL is empty");
                return false;
            }
            return capture_notify::http::SendDiscord(url, title, body, error, &httpCancel);
        }
        if (ch == "telegram") {
            const std::string token = Trim(s.telegramToken);
            const std::string chat = Trim(s.telegramChatId);
            if (token.empty() || chat.empty()) {
                error = Tr("push.error.tg_missing", "Bot token or Chat ID is empty");
                return false;
            }
            return capture_notify::http::SendTelegram(Trim(s.telegramApi), token, chat, title, body, error, &httpCancel);
        }
        if (ch == "custom") {
            const std::string url = Trim(s.customWebhook);
            if (url.empty()) {
                error = Tr("push.error.webhook_missing", "Webhook URL is empty");
                return false;
            }
            return capture_notify::http::SendCustomWebhook(url, title, body, error, &httpCancel);
        }
        error = "Unknown channel";
        return false;
    }

    void EnqueueOne(Outgoing item) {
        std::size_t dropped = 0;
        {
            std::scoped_lock guard(queueLock);
            while (queue.size() >= kMaxQueueSize) {
                queue.pop_front();
                ++dropped;
            }
            queue.push_back(std::move(item));
        }
        if (dropped > 0) Log(CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
            "Azur Daily push: send queue full, dropped " + std::to_string(dropped) + " oldest message(s)");
        queueCv.notify_one();
    }

    void EnqueueFresh(std::string line) {
        EnqueueOne(Outgoing{std::move(line), false, {}, std::nullopt});
    }

    void WorkerLoop() {
        while (true) {
            std::deque<Outgoing> batch;
            {
                std::unique_lock guard(queueLock);
                queueCv.wait(guard, [&] { return stopWorker.load(std::memory_order_acquire) || !queue.empty(); });
                if (stopWorker.load(std::memory_order_acquire) && queue.empty()) return;
                const bool immediate = !queue.empty() && queue.front().test;
                if (!immediate) {
                    queueCv.wait_for(guard, std::chrono::milliseconds(800),
                                     [&] { return stopWorker.load(std::memory_order_acquire); });
                }
                batch.swap(queue);
            }
            if (stopWorker.load(std::memory_order_acquire)) return;
            if (batch.empty()) continue;

            Settings s;
            {
                std::scoped_lock guard(lock);
                s = settings;
            }
            std::vector<Outgoing> singleTests;
            std::vector<std::string> broadcastLines;
            std::optional<Settings> broadcastTestSettings;
            bool broadcastHasTest = false;
            for (auto& item : batch) {
                if (!item.targetChannel.empty()) {
                    singleTests.push_back(std::move(item));
                } else {
                    if (item.test) {
                        broadcastHasTest = true;
                        if (item.settingsSnapshot) broadcastTestSettings = std::move(item.settingsSnapshot);
                    }
                    broadcastLines.push_back(std::move(item.text));
                }
            }

            const std::string stamp = ClockText();
            const std::string sep = Tr("push.common.sep", ", ");
            for (const auto& testItem : singleTests) {
                if (stopWorker.load(std::memory_order_acquire)) return;
                const Settings& testSettings = testItem.settingsSnapshot ? *testItem.settingsSnapshot : s;
                std::string label, err;
                const std::string title = Tr("push.test_title", "Azur Daily push test");
                const std::string body = "[" + stamp + "] " + testItem.text;
                if (SendOneChannel(testSettings, testItem.targetChannel, title, body, label, err)) {
                    std::string_view args[]{label};
                    const auto msg = Fmt("push.status.test_ok", "Test sent: {0}", args);
                    RecordHistory(stamp, true, msg, {});
                    Log(CABBIRD_CORE_LOG_LEVEL_V1_INFO, "Azur Daily push: " + msg);
                } else if (!stopWorker.load(std::memory_order_acquire)) {
                    std::string_view args[]{label, err};
                    const auto msg = Fmt("push.status.test_fail", "Test failed ({0}): {1}", args);
                    RecordHistory(stamp, false, {}, msg);
                    Log(CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "Azur Daily push: " + msg);
                }
            }
            if (broadcastLines.empty()) continue;
            const Settings& broadcastSettings = broadcastTestSettings ? *broadcastTestSettings : s;
            if (!broadcastSettings.enabled && !broadcastHasTest) continue;

            std::vector<std::string> channels;
            if (broadcastSettings.smtpEnabled) channels.push_back("smtp");
            if (broadcastSettings.serverChanEnabled) channels.push_back("serverchan");
            if (broadcastSettings.pushPlusEnabled) channels.push_back("pushplus");
            if (broadcastSettings.barkEnabled) channels.push_back("bark");
            if (broadcastSettings.weComEnabled) channels.push_back("wecom");
            if (broadcastSettings.dingTalkEnabled) channels.push_back("dingtalk");
            if (broadcastSettings.feishuEnabled) channels.push_back("feishu");
            if (broadcastSettings.discordEnabled) channels.push_back("discord");
            if (broadcastSettings.telegramEnabled) channels.push_back("telegram");
            if (broadcastSettings.customEnabled) channels.push_back("custom");
            if (channels.empty()) {
                const auto msg = Tr("push.error.no_channel", "No push channel is enabled");
                RecordHistory(stamp, false, {}, msg);
                Log(CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "Azur Daily push: " + msg);
                continue;
            }
            std::string body;
            for (const auto& line : broadcastLines) body += "[" + stamp + "] " + line + "\n";
            std::string title;
            if (broadcastHasTest && broadcastLines.size() == 1) {
                title = Tr("push.test_title", "Azur Daily push test");
            } else if (broadcastLines.size() == 1) {
                title = broadcastLines.front();
            } else {
                const auto countText = std::to_string(broadcastLines.size());
                std::string_view args[]{broadcastLines.back(), countText};
                title = Fmt("push.multi_title", "{0} ({1} items)", args);
            }
            std::vector<std::string> okChannels;
            std::vector<std::string> failDetails;
            for (const auto& ch : channels) {
                if (stopWorker.load(std::memory_order_acquire)) return;
                std::string label, err;
                if (SendOneChannel(broadcastSettings, ch, title, body, label, err)) {
                    okChannels.push_back(label);
                } else {
                    if (stopWorker.load(std::memory_order_acquire)) return;
                    failDetails.push_back(label + "(" + err + ")");
                }
            }
            if (!okChannels.empty()) {
                const auto lineCount = std::to_string(broadcastLines.size());
                const auto okList = JoinNames(okChannels, sep);
                const auto okCount = std::to_string(okChannels.size());
                const auto totalCount = std::to_string(channels.size());
                std::string_view args[]{lineCount, okList, okCount, totalCount};
                const auto summary = Fmt("push.status.sent_summary", "Sent {0} -> {1} ({2}/{3})", args);
                std::string partialErr;
                if (!failDetails.empty()) {
                    const auto fails = JoinNames(failDetails, "; ");
                    std::string_view fargs[]{fails};
                    partialErr = Fmt("push.status.partial_fail", "Partial failure: {0}", fargs);
                }
                RecordHistory(stamp, true, summary, partialErr);
                Log(CABBIRD_CORE_LOG_LEVEL_V1_INFO, "Azur Daily push: " + summary);
                if (!partialErr.empty()) Log(CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "Azur Daily push: " + partialErr);
            } else {
                const auto fails = JoinNames(failDetails, "; ");
                std::string_view fargs[]{fails};
                const auto allErr = Fmt("push.status.all_fail", "All channels failed: {0}", fargs);
                RecordHistory(stamp, false, {}, allErr);
                Log(CABBIRD_CORE_LOG_LEVEL_V1_WARNING, "Azur Daily push: " + allErr);
            }
        }
    }

    void StartWorker() {
        if (!ready) return;
        running.store(true, std::memory_order_release);
        smtpCancel.Reset();
        httpCancel.Reset();
        {
            std::scoped_lock guard(queueLock);
            stopWorker.store(false, std::memory_order_release);
        }
        try {
            worker = std::thread([this] { WorkerLoop(); });
        } catch (...) {
            Log(CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                Tr("push.log.worker_failed", "Azur Daily push: failed to start sender thread"));
        }
    }

    void StopWorkerOnly() {
        {
            std::scoped_lock guard(queueLock);
            stopWorker.store(true, std::memory_order_release);
        }
        smtpCancel.Cancel();
        httpCancel.Cancel();
        queueCv.notify_all();
        if (worker.joinable()) worker.join();
        {
            std::scoped_lock guard(queueLock);
            stopWorker.store(false, std::memory_order_release);
            queue.clear();
        }
        smtpCancel.Reset();
        httpCancel.Reset();
    }

    bool Stop() {
        running.store(false, std::memory_order_release);
        StopWorkerOnly();
        SaveLogState();
        if (!ready) return true;
        return config.Stop();
    }

    void Update(bool inWorld) {
        if (!ready || !running.load(std::memory_order_acquire)) return;
        try {
            const auto now = Clock::now();
            Settings snapshot;
            {
                std::scoped_lock guard(lock);
                snapshot = settings;
            }
            if (now >= nextRouteSync) {
                nextRouteSync = now + std::chrono::milliseconds(2000);
                SyncRouteFilter();
            }
            if (now >= nextLogPoll) {
                nextLogPoll = now + std::chrono::milliseconds(500);
                const auto oldOffset = logOffset;
                const auto oldSeq = logSeq;
                const auto oldSession = logSession;
                PollLog(snapshot);
                if (logOffset != oldOffset || logSeq != oldSeq || logSession != oldSession) SaveLogState();
            }
            if (snapshot.enabled && inWorld && il2cpp && now >= nextMonitor) {
                nextMonitor = now + std::chrono::milliseconds(1500);
                try {
                    static_cast<void>(il2cpp->with_runtime_v2(il2cpp->user, GameTick, this));
                } catch (...) {}
            }
            if (!snapshot.enabled) dexBaseline = false;
            if (snapshot.enabled && snapshot.notifyStall) {
                bool alert{};
                {
                    std::scoped_lock guard(lock);
                    if (stallArmed && !stallAlertSent && now - lastKillActivity >= kStallTimeout) {
                        stallAlertSent = true;
                        alert = true;
                    }
                }
                if (alert) {
                    EnqueueFresh(Tr("push.stall", "Auto-capture may be stalled; please check your game"));
                    Log(CABBIRD_CORE_LOG_LEVEL_V1_WARNING,
                        Tr("push.log.stall_triggered",
                           "Azur Daily push: no kills for 30 minutes while Route Capture is active; stall alert sent"));
                }
            } else {
                std::scoped_lock guard(lock);
                stallArmed = false;
                stallAlertSent = false;
            }
        } catch (...) {}
    }
};

} // namespace skd_push
