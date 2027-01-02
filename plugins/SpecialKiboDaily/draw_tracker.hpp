// SPDX-License-Identifier: AGPL-3.0-only
#pragma once

#include "cabbird/gacha/tracker.hpp"

namespace skd_draw {

inline CabbirdStatusV1 Load(const CabbirdHostApiV1* host, const sdk::Localizer& text, std::string_view client,
                           std::unique_ptr<Context>& output) noexcept {
    if (!host || output) return Status(CABBIRD_STATUS_V1_INVALID_ARGUMENT);
    try {
        auto c = std::make_unique<Context>(text, client);
        const auto status = Bind(host, c.get());
        if (!Succeeded(status)) return status;
        output = std::move(c);
        return Ok();
    } catch (...) { return Status(CABBIRD_STATUS_V1_FAILED); }
}

inline CabbirdStatusV1 Start(Context* c) noexcept { return c ? RegisterCleanup(*c) : Ok(); }
inline CabbirdStatusV1 Stop(Context* c) noexcept { return c ? Stop(c, 0u) : Ok(); }
inline void Update(Context* c) noexcept { if (c) Update(c, 0.); }

inline std::shared_ptr<const View> Snapshot(const Context* c, std::string_view account) {
    if (!c || c->client.empty() || account.empty()) return {};
    const auto view = c->view.load();
    if (!view || view->state != View::Ready || !view->infos || view->account != account) return {};
    return view;
}

} // namespace skd_draw
