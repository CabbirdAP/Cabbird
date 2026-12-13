[CmdletBinding()]
param([string]$Package)

$ErrorActionPreference = 'Stop'
if (!$Package) { $Package = Join-Path $PSScriptRoot '..\plugins\DamageStats' }
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.Drawing
$assets = Join-Path (Resolve-Path -LiteralPath $Package).Path 'assets'
$rules = Get-Content -LiteralPath (Join-Path $assets 'build-rules.json') -Raw -Encoding UTF8 | ConvertFrom-Json

function Test-IconPixels([IO.MemoryStream]$Stream) {
    $bytes = $Stream.GetBuffer()
    if ($Stream.Length -lt 45 -or
        [BitConverter]::ToString($bytes, 0, 8) -ne '89-50-4E-47-0D-0A-1A-0A' -or
        [BitConverter]::ToString($bytes, $Stream.Length - 12, 12) -ne '00-00-00-00-49-45-4E-44-AE-42-60-82') {
        throw 'Not a complete PNG'
    }
    $Stream.Position = 0
    $image = [Drawing.Image]::FromStream($Stream, $false, $true)
    try {
        if ($image.Width -gt 2048 -or $image.Height -gt 2048) { throw 'Image exceeds report renderer dimensions' }
        # Decode the whole surface. Premultiplication ignores invisible RGB, but
        # preserves alpha variation in single-colour skill glyphs.
        $rect = [Drawing.Rectangle]::new(0, 0, $image.Width, $image.Height)
        $bits = $image.LockBits($rect, [Drawing.Imaging.ImageLockMode]::ReadOnly,
            [Drawing.Imaging.PixelFormat]::Format32bppPArgb)
        try {
            # GDI+ can decode invalid PNG row filters as solid horizontal bands.
            $width = $image.Width
            $pixels = [int[]]::new($width)
            for ($row = 0; $row -lt $image.Height; ++$row) {
                $line = [IntPtr]::Add($bits.Scan0, $row * $bits.Stride)
                [Runtime.InteropServices.Marshal]::Copy($line, $pixels, 0, $width)
                $first = $pixels[0]
                for ($i = 1; $i -lt $width; ++$i) {
                    if ($pixels[$i] -ne $first) { return }
                }
            }
            throw 'Fully transparent, solid-colour or horizontally banded PNG'
        } finally { $image.UnlockBits($bits) }
    } finally { $image.Dispose() }
}

$names = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
$archive = [IO.Compression.ZipFile]::OpenRead((Join-Path $assets 'icons.zip'))
$size = 0L
try {
    foreach ($entry in $archive.Entries) {
        $name = $entry.FullName
        if (!$names.Add($name)) { throw "Duplicate DamageStats icon: $name" }
        if ($name -cnotmatch '^(?:hero|kibo|skill|element|essence|hero-element|kibo-element)-[0-9]+\.png\z') {
            throw "Unexpected DamageStats icon name: $name"
        }
        # Match ReportIcons::Load limits. Legacy element art is checked but not loaded.
        if (!$entry.Length -or $entry.Length -gt 1MB) { throw "Invalid icon size: $name" }
        if ($name -notmatch '^(hero|kibo)-element-') { $size += $entry.Length }
        if ($size -gt 32MB) { throw "ReportIcons exceeds 32 MiB at $name" }
        $buffer = [IO.MemoryStream]::new([int]$entry.Length)
        try {
            $source = $entry.Open()
            try { $source.CopyTo($buffer) } finally { $source.Dispose() }
            if ($buffer.Length -ne $entry.Length) { throw 'Truncated ZIP entry' }
            Test-IconPixels $buffer
        } catch {
            throw "DamageStats icon $name failed validation: $($_.Exception.Message)"
        } finally { $buffer.Dispose() }
    }
} finally { $archive.Dispose() }

function Get-RuleIds([string]$Field) {
    $ids = $rules.$Field.PSObject.Properties.Name
    if (!$ids -or ($ids -notmatch '^[0-9]+$')) { throw "Invalid DamageStats rules: $Field" }
    $ids
}

# These two non-capturable, unlisted units have no verified portrait in the source catalogs.
$kibo = @(Get-RuleIds 'kibo_elements' | Where-Object { $_ -notin '500613','500638' })
$heroes = @(Get-RuleIds 'hero_elements' | Where-Object { $_ -notin '16001','17001','18001','19001','199999' })
$heroes += '1010101','199011','199012','1070011','104001','1070031'
$essences = @(Get-RuleIds 'essence_rarity')
$required = @{ kibo = $kibo; hero = $heroes; essence = $essences }
foreach ($kind in $required.Keys) {
    foreach ($id in $required[$kind]) {
        if (!$names.Contains("$kind-$id.png")) { throw "Missing DamageStats icon: $kind-$id.png" }
    }
}
Write-Host "DamageStats icons OK ($($names.Count) PNGs, $size loaded bytes, $($kibo.Count) Kibo, $($heroes.Count) heroes, $($essences.Count) essences)"
