# Product compatibility entry point; validation lives in the shared framework.
param([string[]]$Plugin)
. (Join-Path $PSScriptRoot 'ABCFrameworkTools.ps1')
$abcTool = Resolve-ABCFrameworkTool 'tools/check_plugin_profiles.ps1'
& $abcTool -ProductRoot (Split-Path -Parent $PSScriptRoot) -BrandPrefix 'cabbird' -BrandPascal 'Cabbird' -Plugin $Plugin -Clients cn,global,jp
exit $LASTEXITCODE
