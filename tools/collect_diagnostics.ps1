param(
    [string]$RuntimeDirectory = '.\Cabbird',
    [string]$Output = ".\cabbird-diagnostics-$((Get-Date).ToString('yyyyMMdd-HHmmss')).zip"
)

. (Join-Path $PSScriptRoot 'ABCFrameworkTools.ps1')
$abcTool = Resolve-ABCFrameworkTool 'tools/collect_diagnostics.ps1'
& $abcTool -BrandPrefix 'cabbird' -GameId 'ap' `
    -RuntimeDirectory $RuntimeDirectory -Output $Output `
    -ProfileDirectories @('profiles/cn', 'profiles/global', 'profiles/jp')
exit $LASTEXITCODE
