#pragma once

#include "community_http.hpp"
#include <cabbird/sdk/base.h>

namespace skd_share {

inline constexpr std::array<int, 3> Periods{1, 7, 30};
inline constexpr std::array<int, 9> Sources{3, -2, 10, -5, 8, 9, 11, -6, -7};

struct SummaryKey {
    std::string region, today;
    int period{}, source{};
    auto operator<=>(const SummaryKey&) const = default;

    bool Valid() const {
        return KnownClient(region) && Date(today) &&
            std::ranges::find(Periods, period) != Periods.end() &&
            std::ranges::find(Sources, source) != Sources.end();
    }

    // Only these three public, whitelisted values leave the client. This
    // request never sees the account, local date, outbox or daily token.
    std::wstring Path() const {
        if (!Valid()) return {};
        return L"/v2/summary?region=" + std::wstring(region.begin(), region.end()) +
            L"&period=" + std::to_wstring(period) + L"&source=" + std::to_wstring(source);
    }
    bool HasOrdinary() const { return source == 10 || source == -5 || source == -6 || source == -7; }
};

struct Summary {
    std::string through;
    std::uint64_t reports{}, active{};
    std::array<std::uint64_t, 6> counts{};
    bool published{};
    std::uint64_t expires{};
};

inline std::optional<Summary> ParseSummary(const SummaryKey& key, std::string_view body) noexcept {
    try {
        if (body.empty() || body.size() > 2048 || !key.Valid()) return {};
        unsigned keys{};
        const auto object = nlohmann::json::parse(body, [&](int depth, auto event, const auto&) {
            if (depth > 2) throw std::invalid_argument("Nested summary");
            if (event == nlohmann::json::parse_event_t::key) ++keys;
            return true;
        });
        if (!object.is_object() || object.size() != 9 || keys != 9 ||
            !object.at("v").is_number_integer() || object.at("v") != 1 ||
            object.at("region") != key.region ||
            !object.at("period").is_number_integer() || object.at("period") != key.period ||
            !object.at("source").is_number_integer() || object.at("source") != key.source ||
            !object.at("published").is_boolean()) return {};
        Summary result;
        object.at("through").get_to(result.through);
        const auto day = Date(result.through);
        if (!day || *Date(key.today) - *day != std::chrono::days(1)) return {};
        object.at("published").get_to(result.published);
        const auto& counts = object.at("counts");
        if (!counts.is_array() || counts.size() != result.counts.size() ||
            !object.at("reports").is_number_unsigned() || !object.at("active").is_number_unsigned()) return {};
        object.at("reports").get_to(result.reports);
        object.at("active").get_to(result.active);
        if (result.active > result.reports || result.active > UINT64_MAX / MaxCount / 1001) return {};
        auto remaining = result.active * MaxCount;
        for (std::size_t i{}; i < counts.size(); ++i) {
            if (!counts[i].is_number_unsigned()) return {};
            counts[i].get_to(result.counts[i]);
            if (result.counts[i] > remaining) return {};
            remaining -= result.counts[i];
        }
        if ((!key.HasOrdinary() && result.counts.front()) || (result.published != (result.reports > 0))) return {};
        result.expires = GetTickCount64() + 600000;
        return result;
    } catch (...) { return {}; }
}

struct SummaryQuery {
    std::map<SummaryKey, Summary> cache;
    std::optional<SummaryKey> pending, failed;
    std::atomic<std::uint64_t> epoch{1};
    std::uint64_t armed{}, retry{};
    CabbirdGenerationHandleV1 task{};
    // Network handles and buffers are used only by the Worker and drained
    // before the plugin is unloaded.
    std::unique_ptr<Exchange> request;
    std::optional<unsigned> completed;
};

} // namespace skd_share
