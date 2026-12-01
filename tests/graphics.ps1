# Graphics-stage checks on the software device: the vertex stage feeds the
# fragment stage, the pair rasterises, and the pixel at the centre is the colour
# the stages computed together.
#
# The geometry stage is a skip, not a pass: the software device reports no
# geometry stage and silently ignores a pipeline that names one, so a draw would
# succeed with the geometry shader never running. SR.VkDraw refuses instead, and
# this script records that as a skip.
#
# usage: pwsh -File tests/graphics.ps1 [-Icd <vk_swiftshader_icd.json>]
param(
    [string]$Configuration = "debug",
    [string]$Icd = ""
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
$bin = Join-Path $root "bin\$Configuration"
$compiler = Join-Path $bin "shader-recomp.exe"
$draw = Join-Path $bin "SR.VkDraw.exe"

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
$env:VK_DRIVER_FILES = $Icd
$env:VK_ICD_FILENAMES = $Icd

$failures = 0

function Translate([string]$name, [string]$stage, [string[]]$extra) {
    $module = Join-Path $env:TEMP "sr_gfx_$name.spv"
    $arguments = @("--arch", "gfx1030", "--stage", $stage, "--test-abi", "--spirv", $module) + $extra +
        @((Join-Path $here "corpus/gfx1030/$name.hsaco"))
    & $compiler @arguments *> $null
    if ($LASTEXITCODE -ne 0) { throw "$name did not translate" }
    return $module
}

$vertex = Translate "triangle" "vertex" @()
$fragment = Translate "solid" "fragment" @()

# The vertex stage builds a triangle from three invocations and the fragment stage
# exports the interpolated red, so the centre pixel is red and the triangle covers
# half the surface.
$output = & $draw $vertex $fragment 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL vertex+fragment: the draw did not run: $($output | Select-Object -First 1)"
    $failures++
}
else {
    $text = ($output | Out-String)
    $pixels = [regex]::Match($text, "pixels written: (\d+)")
    $centre = [regex]::Match($text, "centre rgba: (.*)")
    if (-not $pixels.Success -or [int]$pixels.Groups[1].Value -le 0) {
        Write-Host "FAIL vertex+fragment: nothing rasterised"
        $failures++
    }
    elseif (-not $centre.Success -or $centre.Groups[1].Value.Trim() -ne "255 0 0 255") {
        Write-Host "FAIL vertex+fragment: expected centre 255 0 0 255, got '$($centre.Groups[1].Value)'"
        $failures++
    }
    else {
        Write-Host "PASS vertex+fragment: $($pixels.Groups[1].Value) pixels, centre $($centre.Groups[1].Value.Trim())"
    }
}

# A fragment stage that samples: the shader samples a two-level image once with a
# bias of 1.0 and once plainly, and exports whether the biased sample reached a
# level-1 texel. Red at the centre is that answer, so the draw proves the sample
# reached the texture through a rasterised pipeline rather than a compute dispatch.
$biasFragment = Translate "imagesamplebfrag" "fragment" @("--user-data", "0,0,0,0,0,0,0,0,0,0,0,0")
$biasOutput = & $draw $vertex $biasFragment 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL fragment+sample: the draw did not run: $($biasOutput | Select-Object -First 1)"
    $failures++
}
else {
    $biasText = ($biasOutput | Out-String)
    $centre = [regex]::Match($biasText, "centre rgba: (.*)")
    if (-not $centre.Success -or $centre.Groups[1].Value.Trim() -ne "255 0 0 255") {
        Write-Host "FAIL fragment+sample: expected centre 255 0 0 255, got '$($centre.Groups[1].Value)'"
        $failures++
    }
    else {
        Write-Host "PASS fragment+sample: the biased sample read level 1 through a rasterised pipeline"
    }
}

# A fragment stage whose MRT export is compressed (two f16 per register) must
# still produce the colour it packed: (1, 0, 0, 1) is red.
$compressed = Translate "comprexp" "fragment" @()
$packedOutput = & $draw $vertex $compressed --clear 000000 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL fragment+compr: the draw did not run: $($packedOutput | Select-Object -First 1)"
    $failures++
}
else {
    $packedText = ($packedOutput | Out-String)
    $centre = [regex]::Match($packedText, "centre rgba: (.*)")
    if (-not $centre.Success -or $centre.Groups[1].Value.Trim() -ne "255 0 0 255") {
        Write-Host "FAIL fragment+compr: expected centre 255 0 0 255, got '$($centre.Groups[1].Value)'"
        $failures++
    }
    else {
        Write-Host "PASS fragment+compr: the packed export unpacked to red"
    }
}

# The geometry stage cannot be checked here: a device without it ignores the
# pipeline, so the tool refuses and the result is a skip with a reason.
$geometry = Translate "geometry" "geometry" @("--gs-vertices", "3")
$emptyVertex = Translate "empty" "vertex" @()
$geometryDraw = & $draw $emptyVertex $fragment --gs $geometry 2>&1
$geometryText = ($geometryDraw | Out-String)
if ($geometryText -match "does not run geometry shaders") {
    Write-Host "SKIP geometry: this device has no geometry stage, so a draw would ignore it"
}
elseif ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL geometry: the draw did not run: $($geometryDraw | Select-Object -First 1)"
    $failures++
}
else {
    $centre = [regex]::Match($geometryText, "centre rgba: (.*)")
    if (-not $centre.Success -or $centre.Groups[1].Value.Trim() -ne "255 0 0 255") {
        Write-Host "FAIL geometry: expected centre 255 0 0 255, got '$($centre.Groups[1].Value)'"
        $failures++
    }
    else {
        Write-Host "PASS geometry: centre $($centre.Groups[1].Value.Trim())"
    }
}

if ($failures -gt 0) { exit 1 }
Write-Host "PASS: the graphics stages rasterise what they compute"
