#pragma once

#include "cabbird/structured_logger.hpp"
#include "cabbird/plugin_catalog.hpp"
#include <abc/plugin_shadow_store.hpp>
#include <utility>

namespace cabbird {

using abc::PluginCacheReclaimResult;
using abc::PluginShadowGeneration;
using abc::PluginShadowResult;
using abc::PluginShadowStoreOptions;
using abc::CreatePluginCacheDirectory;
using abc::RemovePluginCacheTree;
using abc::ReclaimStalePluginCaches;

class PluginShadowStore final {
public:
    explicit PluginShadowStore(std::filesystem::path root) : shared_(std::move(root), {false}) {}
    [[nodiscard]] PluginShadowResult Stage(const PluginCatalogEntry& entry) { return shared_.Stage(entry); }
    void Retire(const PluginShadowGeneration& value) noexcept { shared_.Retire(value); }
    void CleanupPluginExcept(std::string_view id, std::optional<std::uint64_t> keep) noexcept {
        shared_.CleanupPluginExcept(id, keep);
    }
    void Cleanup() noexcept { shared_.Cleanup(); }
    [[nodiscard]] const std::filesystem::path& Root() const noexcept { return shared_.Root(); }
private:
    abc::PluginShadowStore shared_;
};

}  // namespace cabbird
