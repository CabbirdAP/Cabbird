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
$portraits = @{}
$archive = [IO.Compression.ZipFile]::OpenRead((Join-Path $assets 'icons.zip'))
$size = 0L
try {
    foreach ($entry in $archive.Entries) {
        $name = $entry.FullName
        if (!$names.Add($name)) { throw "Duplicate DamageStats icon: $name" }
        if ($name -cnotmatch '^(?:hero|kibo|skill|element|essence|hero-element|kibo-element)-[0-9]+\.png\z') {
            throw "Unexpected DamageStats icon name: $name"
        }
        # Match ReportIcons::Load limits. Element badges are now loaded for unit cards.
        if (!$entry.Length -or $entry.Length -gt 1MB) { throw "Invalid icon size: $name" }
        $size += $entry.Length
        if ($size -gt 32MB) { throw "ReportIcons exceeds 32 MiB at $name" }
        $buffer = [IO.MemoryStream]::new([int]$entry.Length)
        try {
            $source = $entry.Open()
            try { $source.CopyTo($buffer) } finally { $source.Dispose() }
            if ($buffer.Length -ne $entry.Length) { throw 'Truncated ZIP entry' }
            Test-IconPixels $buffer
            if ($name -match '^kibo-([0-9]+)\.png$') {
                $portraits[$Matches[1]] = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($buffer.ToArray()))
            }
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
$catalog = Get-Content -LiteralPath (Join-Path $assets 'combat-catalog.json') -Raw -Encoding UTF8 | ConvertFrom-Json -AsHashtable
foreach ($entry in $catalog.skill_aliases.GetEnumerator()) {
    if ($entry.Key -notmatch '^[0-9]+$' -or !$names.Contains("skill-$($entry.Value).png")) {
        throw "Unresolved DamageStats skill artwork: $($entry.Key) -> $($entry.Value)"
    }
}
# Same name, different art; and distinct catalog IDs that intentionally share a portrait.
foreach ($pair in '500024:500298','500022:500072','500072:500356') {
    $base,$form = $pair.Split(':')
    if ($portraits[$base] -eq $portraits[$form]) { throw "Lost distinct Kibo portrait: $pair" }
}
foreach ($pair in '500072:501017','500356:501018','500156:500747','500133:500754','500610:500640','500026:500359') {
    $base,$form = $pair.Split(':')
    if ($portraits[$base] -ne $portraits[$form]) { throw "Kibo portrait no longer matches shared game art: $pair" }
}
foreach ($locale in 'zh-CN','ja-JP') {
    $base = Get-Content -LiteralPath (Join-Path $assets "$locale.json") -Raw -Encoding UTF8 | ConvertFrom-Json -AsHashtable
    $labels = $catalog[$locale]
    foreach ($id in $heroes) {
        if (!$base.hero[$id] -and !$labels.hero[$id] -and !$labels.outfit[$id]) { throw "Missing $locale hero: $id" }
    }
    foreach ($id in $kibo) {
        if (!$base.pet[$id]) { throw "Missing $locale Kibo: $id" }
    }
    foreach ($id in $catalog.combat_skills) {
        $title = $labels.skill[$id] ?? $base.skill[$id]
        if (!$title -or $title -match '^(?:[0-9]+$|Skill[0-9]|备用技能|予備スキル)|普攻[0-9]|通常攻撃[0-9]') {
            throw "Unresolved $locale combat skill: $id"
        }
    }
}
if (($catalog.combat_skills | Sort-Object -Unique).Count -lt 750) { throw "Missing DamageStats combat skills" }
foreach ($id in $catalog.combat_skills) {
    if (!$names.Contains("skill-$id.png") -and !$catalog.skill_aliases.ContainsKey($id)) {
        throw "Missing DamageStats combat skill: $id"
    }
}
foreach ($id in 0..9) {
    foreach ($kind in 'hero', 'kibo') {
        if (!$names.Contains("$kind-element-$id.png")) { throw "Missing $kind element $id" }
    }
}
Write-Host "DamageStats icons OK ($($names.Count) PNGs, $size loaded bytes, $($kibo.Count) Kibo, $($heroes.Count) heroes, $($essences.Count) essences, $($catalog.combat_skills.Count) combat skills)"
