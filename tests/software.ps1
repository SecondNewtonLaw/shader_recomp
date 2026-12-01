# Runs the corpus through a *software* Vulkan implementation, so the SPIR-V this
# project emits is checked against a second, independent Vulkan implementation
# and not only against the installed vendor driver.
#
# SwiftShader is the software device Chrome, Edge and Steam ship. It implements
# Vulkan 1.3 without SPV_KHR_physical_storage_buffer and without float16
# conversions, so fixtures whose modules use the physical-pointer buffer model
# (`device.load`/`device.store`, which the V# path needs) or half-precision
# arithmetic are reported as unsupported by the device rather than as failures -
# that is a property of the device, not of the translation.
#
# usage: pwsh -File tests/software.ps1 [-Icd <path to vk_swiftshader_icd.json>]
param(
    [string]$Configuration = "debug",
    [string]$Bin = "",
    [string]$Icd = ""
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
if ([string]::IsNullOrEmpty($Bin)) {
    $Bin = Join-Path $root "bin\$Configuration"
}

# Find a SwiftShader manifest if none was named: Chromium/Edge/Steam all ship one.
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
        if ($found) {
            $Icd = $found.FullName
            break
        }
    }
}
if ([string]::IsNullOrEmpty($Icd) -or -not (Test-Path $Icd)) {
    Write-Host "no SwiftShader manifest found; pass -Icd <vk_swiftshader_icd.json>"
    exit 1
}

$env:VK_DRIVER_FILES = $Icd
$env:VK_ICD_FILENAMES = $Icd

$driver = Join-Path $Bin "shader-recomp.exe"
$vkrun = Join-Path $Bin "SR.VkRun.exe"
$work = Join-Path $env:TEMP "sr-software"
New-Item -ItemType Directory -Force $work | Out-Null

Write-Host "device: SwiftShader ($Icd)"

$options = @{
    "scalarcmpk" = @("--user-data-push", "4")
    "vop1misc" = @()
    "vop2misc" = @()
    "controlflow" = @()
    "divfix" = @()
    "dsmisc" = @()
    "buffernarrow" = @("--user-data-push", "4", "--buffer-abi", "ssbo")
    "memory" = @()
    "bufferwide" = @("--user-data-push", "4", "--buffer-abi", "ssbo")
    "tbufferfmt" = @("--user-data-push", "4", "--buffer-abi", "ssbo")
    "tbufferstore" = @("--user-data-push", "4", "--buffer-abi", "ssbo")
    "tbufferxyzw" = @("--user-data-push", "4", "--buffer-abi", "ssbo")
    "tbuffer" = @("--user-data-push", "4", "--buffer-abi", "ssbo")
    "typedmubuf" = @("--user-data-push", "5", "--buffer-format", "56", "--buffer-abi", "ssbo")
    "typedbufd16" = @("--user-data-push", "5", "--buffer-format", "29", "--buffer-abi", "ssbo")
    "typedbufd16hi" = @("--user-data-push", "5", "--buffer-format", "29", "--buffer-abi", "ssbo")
    "imagesampleo" = @("--user-data-push", "12")
    "imagesamplecl" = @("--user-data-push", "12")
    "imagegetlod" = @("--user-data-push", "12")
    "imagegather4o" = @("--user-data-push", "12")
    "imagegather4co" = @("--user-data-push", "12")
    "imagegather4cl" = @("--user-data-push", "12")
    "imagecd" = @("--user-data-push", "12")
    "imagesamplecdo" = @("--user-data-push", "12")
    "imagesamplecb" = @("--user-data-push", "12")
    "imagesampleg16" = @("--user-data-push", "12")
    "imageatomicfmin" = @("--user-data-push", "12", "--image-format", "r32f")
    "userdatavalues" = @("--user-data-push", "4", "--user-data", "7,9,256,74565")
    "atomicf64" = @("--user-data-push", "5")
    "sdwa" = @()
    "perms" = @()
    "andn2" = @()
    "med3" = @()
    "classcmp" = @()
    "fmalegacy" = @()
    "madak" = @()
    "execmask" = @()
    "memrealtime" = @()
    "imageloadby" = @("--user-data-push", "4")
    "imagestoreby" = @("--user-data-push", "4")
    "gwsops" = @()
}

$ran = 0
$skipped = 0
$unsupported = 0
$failed = 0
$supportScanner = Join-Path $root "tools/spirv_device_support.py"
$python = (Get-Command python -ErrorAction SilentlyContinue)
if ($null -eq $python) {
    Write-Host "python is needed for the device-support scan; none is on PATH"
    exit 1
}
foreach ($directory in (Get-ChildItem (Join-Path $here "corpus") -Directory | Sort-Object Name)) {
    foreach ($fixture in (Get-ChildItem $directory.FullName -Filter *.hsaco | Sort-Object Name)) {
        $name = $fixture.BaseName
        $optionsFor = if ($options.ContainsKey($name)) { $options[$name] } else { @("--test-abi") }
        if (-not ($optionsFor -contains "--test-abi")) { $optionsFor = @("--test-abi") + $optionsFor }
        $module = Join-Path $work "$($directory.Name)-$name.spv"
        $arguments = @("--arch", $directory.Name, "--stage", "compute", "--spirv", $module) + $optionsFor + @($fixture.FullName)
        $output = & $driver @arguments 2>&1
        if ($LASTEXITCODE -ne 0) {
            continue # refused by design or not translated; the sweep owns those
        }

        # Ask the module before the device sees it. SwiftShader aborts the whole
        # process on an instruction it does not implement, so a construct it lacks
        # has to be recognised here rather than discovered by crashing.
        $support = & $python.Source $supportScanner $module 2>&1
        if ($LASTEXITCODE -ne 0) {
            $skipped++
            Write-Host ("SKIP {0}/{1}: {2}" -f $directory.Name, $name, ($support -split "`n" | Select-Object -First 1))
            continue
        }

        $run = & $vkrun $module 4 2>&1
        $text = ($run | Out-String)
        if ($LASTEXITCODE -eq 0) {
            $ran++
        } elseif ($text -match "UNSUPPORTED|UNREACHABLE|Unsupported capability") {
            $unsupported++
            $reason = ($text -split "`n" | Where-Object { $_ -match "UNREACHABLE|UNSUPPORTED" } | Select-Object -Last 1)
            Write-Host ("DISPATCHED-UNSUPPORTED {0}/{1}: {2}" -f $directory.Name, $name, $reason)
        } else {
            $failed++
            Write-Host ("FAIL {0}/{1}: {2}" -f $directory.Name, $name, ($text -split "`n" | Select-Object -First 1))
        }
    }
}

Write-Host ""
Write-Host "software device: $ran modules executed, $skipped skipped (constructs this device lacks), $unsupported unsupported after dispatch, $failed failed"
if ($failed -gt 0) { exit 1 }
