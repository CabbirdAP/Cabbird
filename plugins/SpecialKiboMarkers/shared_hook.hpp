#pragma once

#include "map_scan_events.hpp"
#include "cabbird/sdk/cpp.hpp"
#include "cabbird/plugin_support/static_method_filter.hpp"
#include <array>
#include <stdexcept>
#include <string>

namespace special_kibo {
class MapScanSendHook final {
public:
    using Result = detail::PacketResult;
    using BeforeReport = Result (*)(void*, CabbirdIl2CppObjectV1*);
    using ReportForwarded = void (*)(void*, Result);
    using ReportFailed = void (*)(void*) noexcept;

    bool Bind(const cabbird::sdk::Host& host) noexcept {
        return hook_.Bind(host);
    }

    void Install(void* context, BeforeReport before, ReportForwarded forwarded, ReportFailed failed) {
        context_ = context; before_ = before; forwarded_ = forwarded; failed_ = failed;
        using cabbird::sdk::StringView;
        const std::array parameters{StringView("NetMsgData"), StringView("Lens.Framework.Managers.NetChannel")};
        const CabbirdUnityMethodRequestV1 method{sizeof(method), CABBIRD_UNITY_METHOD_V1_STATIC,
            StringView("GameAssembly.dll"), StringView("Azur.Gameplay.Core.Net.NetManager"),
            StringView("SendMsg"), StringView("System.Void"), parameters.data(), parameters.size()};
        // ABCFramework runs the highest priority first.
        const auto status = hook_.Install(*this, method, "special-kibo.map-scan", CABBIRD_HOOK_PRIORITY_V2_HIGH);
        if (!cabbird::sdk::Succeeded(status)) ThrowStatus("install", status);
    }

    bool Installed() const noexcept { return hook_.Installed(); }
    void Refresh() {
        if (!Installed()) return;
        const auto status = hook_.Refresh();
        if (!cabbird::sdk::Succeeded(status)) ThrowStatus("refresh", status);
    }
    void Release() {
        const auto status = hook_.Release();
        if (!cabbird::sdk::Succeeded(status)) ThrowStatus("release", status);
    }

    void OnCall(const CabbirdIl2CppApiV2&, CabbirdIl2CppObjectV1* object, const auto& forward) noexcept {
        Result result = Result::Failed;
        try {
            result = before_(context_, object);
        } catch (...) {
            // Observation errors must not suppress the original call.
        }
        if (result == Result::Failed) failed_(context_);

        try {
            forward();
            if (result != Result::Failed) forwarded_(context_, result);
        } catch (...) {
            if (result != Result::Failed) failed_(context_);
        }
    }

private:
    static void ThrowStatus(const char* operation, CabbirdStatusV1 status) {
        auto detail = std::string("cabbird.unity.method-hook.") + operation + " code=" + std::to_string(status.code);
        if (status.message.data && status.message.size) detail += " " + std::string(status.message.data, status.message.size);
        throw std::runtime_error(detail);
    }
    cabbird::plugins::StaticMethodFilter<MapScanSendHook, std::int32_t> hook_;
    void* context_{};
    BeforeReport before_{};
    ReportForwarded forwarded_{};
    ReportFailed failed_{};
};
} // namespace special_kibo
