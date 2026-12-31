# Product dependency inventory; archive and SPDX algorithms live in the shared framework.
function Get-CabbirdSbomDependencies([string]$Component) {
    # Versions here are the pins in CMakeLists.txt's FetchContent block and the sources are
    # the same upstream tags NOTICE names.  They are listed per component because a
    # dependency belongs to the archive that actually contains its object code: the runtime
    # statically links all five; cabbird-plugin uses JSON and schema validation;
    # the SDK contains source contracts and headers.
    $all = @(
        [pscustomobject]@{
            Id = 'SPDXRef-Dependency-imgui'; Name = 'Dear ImGui'; Version = '1.91.9b'
            License = 'MIT'; Source = 'https://github.com/ocornut/imgui/tree/v1.91.9b'
        },
        [pscustomobject]@{
            Id = 'SPDXRef-Dependency-minhook'; Name = 'MinHook'; Version = '1.3.4'
            License = 'BSD-2-Clause'; Source = 'https://github.com/TsudaKageyu/minhook/tree/v1.3.4'
        },
        [pscustomobject]@{
            Id = 'SPDXRef-Dependency-nlohmann-json'; Name = 'JSON for Modern C++'; Version = '3.11.3'
            License = 'MIT'; Source = 'https://github.com/nlohmann/json/tree/v3.11.3'
        },
        [pscustomobject]@{
            Id = 'SPDXRef-Dependency-json-schema-validator'; Name = 'Modern C++ JSON schema validator'; Version = '2.3.0'
            License = 'MIT'; Source = 'https://github.com/pboettch/json-schema-validator/tree/2.3.0'
        },
        [pscustomobject]@{
            Id = 'SPDXRef-Dependency-miniz'; Name = 'miniz'; Version = '3.0.2'
            License = 'MIT'; Source = 'https://github.com/richgel999/miniz/releases/tag/3.0.2'
        },
        [pscustomobject]@{
            Id = 'SPDXRef-Dependency-abcframework'; Name = 'ABCFramework'; Version = '1.1.1'
            License = 'AGPL-3.0-only'; Source = 'https://github.com/DetourWorks/ABCFramework'
        }
    )
    switch ($Component) {
        'Runtime' { return $all }
        'Tools' { return @($all | Where-Object { $_.Id -in @(
            'SPDXRef-Dependency-nlohmann-json', 'SPDXRef-Dependency-json-schema-validator', 'SPDXRef-Dependency-abcframework') }) }
        default { return @() }
    }
}

. (Join-Path $PSScriptRoot 'ABCFrameworkTools.ps1')
$abcArtifactBuild = if (Get-Variable BuildDirectory -ErrorAction SilentlyContinue) { $BuildDirectory } else { '.build/windows-vs2022' }
. (Resolve-ABCFrameworkTool 'tools/release_artifacts.ps1' -BuildDirectory $abcArtifactBuild) -BrandPascal 'Cabbird' -NamespaceBaseUri 'https://cabbird.invalid/spdx' -DependencyProvider ${function:Get-CabbirdSbomDependencies}
