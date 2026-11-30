# Runs a fixture on the software device with every CPU-side Khronos validation
# feature on, and fails if the layer reports a single error.
#
# This exists because the harness itself was the danger: validation found that
# the shader buffer was created with VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT
# while its memory was not allocated with the matching flag (so every physical
# pointer the shader formed was undefined), that a linear-tiled RGBA32F image was
# bound as a storage image although that format has no storage feature, that a
# two-level linear image exceeded the format's one allowed level, that the depth
# surface was moved to a depth layout without depth-attachment usage, and that
# mip level 1 was read while still UNDEFINED. A vendor driver hit by that can
# reset the display, so the checks run on SwiftShader and nothing here creates a
# device on a vendor GPU.
#
# usage: pwsh -File tests/validated.ps1 [-Fixture gfx1030/imagecd] [-Options "--user-data-push","12"] [-Words 4]
param(
    [string]$Fixture = "gfx1030/imagecd",
    [string[]]$Options = @("--user-data-push", "12"),
    [int]$Words = 4,
    # Extra arguments for SR.VkRun, such as --msaa.
    [string[]]$RunnerArgs = @(),
    [string]$Configuration = "debug",
    [string]$Icd = ""
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
$bin = Join-Path $root "bin\$Configuration"
$compiler = Join-Path $bin "shader-recomp.exe"
$runner = Join-Path $bin "SR.VkRun.exe"
$input = Join-Path $here "corpus\$Fixture.hsaco"
if (-not (Test-Path $input)) { throw "no fixture at $input" }

if ([string]::IsNullOrEmpty($Icd)) {
    $candidates = @(
        "$env:LOCALAPPDATA\ms-playwright",
        "$env:ProgramFiles\Google\Chrome\Application",
        "${env:ProgramFiles(x86)}\Microsoft\Edge\Application",
        "${env:ProgramFiles(x86)}\Steam\bin\cef"
    ) | Where-Object { Test-Path $_ }
    foreach ($candidate in $candidates) {
        $found = Get-ChildItem -Path $candidate -Recurse -Filter "vk_swiftshader_icd.json" -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($null -ne $found) { $Icd = $found.FullName; break }
    }
}
if ([string]::IsNullOrEmpty($Icd) -or -not (Test-Path $Icd)) {
    throw "no SwiftShader manifest found; pass -Icd <vk_swiftshader_icd.json>"
}

# Every validation feature the layer offers on the CPU. GPU-assisted validation
# is deliberately absent: it needs a real GPU to instrument and would undo the
# point of running on the software device.
$settings = Join-Path $env:TEMP "sr-vk-settings"
New-Item -ItemType Directory -Force $settings | Out-Null
@'
khronos_validation.report_flags = error,warn,perf,info,verbose
khronos_validation.validate_core = true
khronos_validation.validate_sync = true
khronos_validation.validate_best_practices = true
khronos_validation.printf_enable = true
khronos_validation.syncval_report_info = true
khronos_validation.syncval_report_error = true
khronos_validation.debug_action = VK_DBG_LAYER_ACTION_LOG_MSG
khronos_validation.log_filename = stdout
'@ | Set-Content (Join-Path $settings "vk_layer_settings.txt") -Encoding ascii

$env:VK_DRIVER_FILES = $Icd
$env:VK_ICD_FILENAMES = $Icd
$env:VK_ADD_LAYER_PATH = "G:\Applications\Vulkan\1.4.350.0\Bin"
$env:VK_INSTANCE_LAYERS = "VK_LAYER_KHRONOS_validation"
$env:VK_LOADER_LAYERS_ENABLE = "VK_LAYER_KHRONOS_validation"
$env:VK_LAYER_SETTINGS_PATH = $settings
$env:VK_LOADER_DEBUG = "error,warn"

$stage = "compute"
if ($Fixture -like "*triangle*" -or $Fixture -like "*empty*") { $stage = "vertex" }
if ($Fixture -like "*solid*" -or $Fixture -like "*imagesamplebfrag*" -or $Fixture -like "*interppair*") { $stage = "fragment" }
if ($Fixture -like "gfx1030/meshngg*") { $stage = "compute" }

$module = Join-Path $env:TEMP ("sr-validated-" + ($Fixture -replace "[/\\]", "-") + ".spv")
$translate = @("--arch", ($Fixture -split "/")[0], "--stage", $stage, "--test-abi", "--spirv", $module) + $Options + @($input)
& $compiler @translate *> $null
if ($LASTEXITCODE -ne 0) { throw "the fixture did not translate" }

$output = & $runner $module $Words @RunnerArgs 2>&1
$wordLine = ($output | Where-Object { $_ -notmatch "^(Validation|\[Vulkan Loader\]|Objects:|Vk|.*VUID|.*spec states|^\s*\[)" } |
    Where-Object { $_ -match "^\d" } | Select-Object -First 1)
$lines = @($output | ForEach-Object { $_ })
$errors = @()
for ($i = 0; $i -lt $lines.Count; ++$i) {
    if ($lines[$i] -notmatch "^Validation Error") { continue }
    # The layer puts the VUID on the first line and the detail on the next few.
    $detail = $lines[$i..([Math]::Min($i + 3, $lines.Count - 1))] -join " "
    $errors += $detail
}
$performance = @($output | Where-Object { $_ -match "^Validation Performance Warning" })

Write-Host "fixture: $Fixture"
Write-Host "words:   $wordLine"
Write-Host "errors:  $($errors.Count)"
Write-Host "perf:    $($performance.Count)"
if ($errors.Count -gt 0) {
    $errors | ForEach-Object { Write-Host "- $_" }
    exit 1
}
Write-Host "PASS: no validation error"
