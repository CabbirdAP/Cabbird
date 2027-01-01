// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "map_scan.hpp"
#include "cabbird/sdk/profile.hpp"
#include "cabbird/sdk/services/ui.h"
#include "cabbird/sdk/services/ui_resources.h"

namespace special_kibo::markers {
struct Context;

// One Game owner per generation. The window only reads published values and
// posts commands. The caller owns the localizer and the containing window.
class Module final {
public:
    Module();
    ~Module();
    CabbirdStatusV1 Bind(const CabbirdHostApiV1*, cabbird::sdk::Localizer&, const cabbird::sdk::Profile&) noexcept;
    CabbirdStatusV1 Start() noexcept;
    CabbirdStatusV1 Stop() noexcept;
    bool Update() noexcept; // One notification per finished sweep, including a partial result.
    void CancelCapture() noexcept;
    void DrawScan(const CabbirdUiServiceV1*, bool* settings = nullptr) noexcept;
    void DrawStatus(const CabbirdUiServiceV1*, bool options = false) noexcept;
    void DrawOptions(const CabbirdUiServiceV1*) noexcept;
    std::int32_t Map() const noexcept;
    bool Running() const noexcept;
private:
    std::unique_ptr<Context> context_;
};
} // namespace special_kibo::markers
