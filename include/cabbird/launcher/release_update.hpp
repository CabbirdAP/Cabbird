#pragma once

#include <abc/launcher/release_update.hpp>
#include <abc/launcher_config.hpp>
#include <array>

namespace cabbird::launcher {
using abc::launcher::release_metadata::kReleaseRepository;
using abc::launcher::release_metadata::kReleasePageUrl;
using abc::launcher::release_metadata::kReleaseRuntimeAssetSuffix;
using abc::launcher::release_metadata::kLauncherExecutableName;
using abc::launcher::release_metadata::kReleaseQuarkUrl;
using abc::launcher::release_metadata::kReleaseBaiduUrl;
// The release lookup and the package download both address github.com, which a restricted network
// may not reach at all. These mirrors take an absolute github.com URL behind their own host and
// forward it, so the same request can be asked through them. They carry the lookup only: the package
// itself is downloaded from the release's own address.
inline constexpr std::array<std::string_view, 5> kGithubProxyPrefixes{
    "https://v4.gh-proxy.org/",
    "https://gh-proxy.org/",
    "https://v6.gh-proxy.org/",
    "https://cdn.gh-proxy.org/",
    "https://axisnow.gh-proxy.org/",
};

using abc::launcher::ReleaseAsset;
using abc::launcher::ReleaseInfo;
using abc::launcher::ParseLatestRelease;
using abc::launcher::FindRuntimeAsset;
using abc::launcher::ReleaseComparison;
using abc::launcher::CompareRelease;
using abc::launcher::PackageCheck;
using abc::launcher::PackageVerification;
using abc::launcher::VerifyReleasePackage;
using abc::launcher::PublishResult;
using abc::launcher::PublishStagedRelease;
using abc::launcher::RemoveUpdateLeftovers;
}
