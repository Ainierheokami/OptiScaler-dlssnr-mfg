param([string]$RepoRoot = (Split-Path -Parent $PSScriptRoot))
$ErrorActionPreference = 'Stop'

$menuDir = Join-Path $RepoRoot 'OptiScaler/menu'
$sources = @('LocalizationSettings.inl', 'Localization.h') | ForEach-Object {
    [IO.File]::ReadAllText((Join-Path $menuDir $_))
}
$entries = [regex]::Matches(($sources -join "`n"),
    '\{\s*"((?:[^"\\]|\\.)*)"\s*,\s*reinterpret_cast<const char\*>\(u8"((?:[^"\\]|\\.)*)"\)\s*\}')
$formatPattern = '(?<!\d)%[-+ #0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?(?:hh|ll|I64|[hljztL])?[diuoxXfFeEgGaAcspn%]'
$translations = [System.Collections.Generic.Dictionary[string,string]]::new([StringComparer]::Ordinal)
foreach ($entry in $entries) {
    $english = $entry.Groups[1].Value
    $chinese = $entry.Groups[2].Value
    if ($translations.ContainsKey($english)) { throw "Duplicate translation: $english" }
    $translations[$english] = $chinese
    $enFormats = ([regex]::Matches([regex]::Unescape($english), $formatPattern) | ForEach-Object Value) -join '|'
    $zhFormats = ([regex]::Matches([regex]::Unescape($chinese), $formatPattern) | ForEach-Object Value) -join '|'
    if ($enFormats -cne $zhFormats) { throw "Format mismatch: $english" }
    $enId = [regex]::Match($english, '##.*$').Value
    $zhId = [regex]::Match($chinese, '##.*$').Value
    if ($enId -cne $zhId) { throw "Widget ID suffix changed: $english" }
}

$settings = [IO.File]::ReadAllText((Join-Path $menuDir 'LocalizationSettings.inl'))
if ($settings -match '[^\x00-\x7f]') { throw 'Use Unicode escapes in the settings dictionary for code-page safety.' }

$menu = [IO.File]::ReadAllText((Join-Path $menuDir 'menu_common.cpp'))
if (-not $menu.Contains('ImGui::OpenPopup(resetPopupTitle)') -or
    -not $menu.Contains('ImGui::BeginPopupModal(resetPopupTitle,')) {
    throw 'Reset popup open/draw must use the same title and stable ID.'
}
foreach ($label in @('Sharpness', 'Camera Near', 'FPS Limit', 'Light Theme', 'Overlay Type',
                      'Enable Magnifier', 'Override Minimum', 'Display Width', 'Render Width')) {
    if (-not $translations.ContainsKey($label)) { throw "Missing setting translation: $label" }
    if (-not $menu.Contains(('MENU_AUTO("{0}")' -f $label))) { throw "Untranslated widget: $label" }
}
foreach ($label in @('Top Left', 'Top Right', 'Bottom Left', 'Bottom Right', 'Just FPS', 'Full',
                      'Detailed', 'Same as menu', 'Neural Rendering', 'FPS Overlay Cycle')) {
    if (-not $translations.ContainsKey($label)) { throw "Missing dropdown/keybind translation: $label" }
}
$nrMenu = [IO.File]::ReadAllText((Join-Path $RepoRoot 'OptiScaler/dlssnr/DlssNr_Menu.cpp'))
if ($nrMenu.Contains('std::string("Reset##")')) { throw 'Model sliders still have English-only resets.' }
if (-not $nrMenu.Contains('Reset##paper-white')) { throw 'Missing paper-white reset.' }
$template = [IO.File]::ReadAllText((Join-Path $RepoRoot 'OptiScaler.ini'))
if ($template -match '(?m)^(RRPasses|RRWorkingScale)=') { throw 'Removed RR tuning remains in the INI template.' }
Write-Output "PASS: $($entries.Count) translations; format placeholders, widget suffixes, settings, resets and RR template."
