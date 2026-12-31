#include <abc/path_utf8.hpp>
#include "cabbird/unity_build_profile.hpp"
#include <utility>

namespace cabbird {
std::filesystem::path DefaultUnityBuildProfilePath(const std::filesystem::path& runtime_root) {
    return runtime_root / L"profiles" / L"cn" / L"unity-build-profiles.json";
}

std::filesystem::path MatchingUnityBuildProfilePath(
    const std::filesystem::path& runtime_root, std::string* error, std::shared_ptr<HookManager> hooks) {
    std::string failures;
    for (const auto client : {L"cn", L"global", L"jp"}) {
        const auto path = runtime_root / L"profiles" / client / L"unity-build-profiles.json";
        std::string reason;
        const auto profile = UnityBuildProfile::LoadFromFile(path, &reason, hooks);
        if (profile.Valid()) {
            const auto entry = profile.Resolve("unity.playerloop.dispatch");
            if (entry.resolved) {
                if (error) error->clear();
                return path;
            }
            reason = entry.how;
        }
        if (!failures.empty()) failures += "; ";
        failures += abc::PathToUtf8(path.parent_path().filename()) + ": " + reason;
    }
    if (error) *error = std::move(failures);
    return {};
}

}
