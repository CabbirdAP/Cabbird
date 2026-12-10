#pragma once
#include "azur/managed.hpp"
#include <cstdint>
#include <string>

// The game's own transfer to another map (the same request MapMarkers makes for a marker of another map).
namespace route_capture {
// Asks the server once; the map loads afterwards. Throws when the request could not be made.
inline void RequestMap(const azur::Managed& m, std::int32_t city) {
    const auto& runtime = m.Context();
    auto* world = runtime.FindClassAnyImage("Lens.Gameplay.Modules.Azur", "AzurWorld");
    const auto* center = world ? runtime.FindMethod(world, "get_proxyCenter", 0) : nullptr;
    auto* proxy = center ? m.Call(center) : nullptr;
    azur::Require(proxy != nullptr, "The map transfer is unavailable");
    auto* births = runtime.FindClassAnyImage("Azur.Gameplay.Table", "TDWorldBorthposTable");
    const auto* query = births ? runtime.FindMethod(births, "QueryCityBirthPos", 2) : nullptr;
    const auto* request = runtime.FindMethod(m.Api().il2cpp_object_get_class(proxy), "RequestTransfer", 8);
    azur::Require(query != nullptr && request != nullptr, "The map transfer is unavailable");
    std::int32_t point{};
    m.Call(query, nullptr, {&city, &point});
    azur::Require(point != 0, "Map " + std::to_string(city) + " has no arrival point");
    std::int32_t loading{}, zero{};
    bool no{};
    m.Call(request, proxy, {&city, &point, &loading, &no, &no, &zero, &zero, nullptr});
}
}
