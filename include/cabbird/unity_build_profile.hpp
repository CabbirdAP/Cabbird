#pragma once
#include <abc/unity/unity_build_profile.hpp>
#include "cabbird/hook_manager.hpp"
#include <utility>

namespace cabbird {
using abc::unity::UnityResolvedMethod;
using abc::unity::UnityProfileMethodEvidence;
// The product selects its own dispatcher evidence; the engine has no game key.
class UnityBuildProfile final : public abc::unity::UnityBuildProfile {
public:
    UnityBuildProfile() = default;
    [[nodiscard]] static UnityBuildProfile LoadFromFile(
        const std::filesystem::path& path, std::string* error,
        std::shared_ptr<HookManager> hooks = {}) {
        return UnityBuildProfile(abc::unity::UnityBuildProfile::LoadFromFile(
            path, error, std::move(hooks), "unity.playerloop.dispatch"));
    }
    [[nodiscard]] static UnityBuildProfile Select(
        const std::filesystem::path& path, std::string_view preferred_id, std::string* error,
        std::shared_ptr<HookManager> hooks = {}) {
        return UnityBuildProfile(abc::unity::UnityBuildProfile::Select(
            path, preferred_id, error, std::move(hooks), "unity.playerloop.dispatch"));
    }
private:
    explicit UnityBuildProfile(abc::unity::UnityBuildProfile value)
        : abc::unity::UnityBuildProfile(std::move(value)) {}
};
[[nodiscard]] std::filesystem::path DefaultUnityBuildProfilePath(const std::filesystem::path& runtime_root);
[[nodiscard]] std::filesystem::path MatchingUnityBuildProfilePath(
    const std::filesystem::path& runtime_root, std::string* error, std::shared_ptr<HookManager> hooks = {});
}
