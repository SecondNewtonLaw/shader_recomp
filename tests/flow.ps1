# Control-flow and data-flow checks on the software device.
#
# Every entry is a shader whose result does not depend on which lane wins: the
# values are uniform, so the words the dispatch stores are the same however the
# wave schedules. They pin the structuring pass and the branch lowering, which
# the interpreter and spirv-val alone cannot do - a wrong branch order still
# produces valid SPIR-V.
#
#   controlflow  two counted loops, then one if/else per loop on the bound's
#                parity, so both branch directions run in one dispatch
#                1003 106
#   flow2        an inner loop nested in an outer one, then a loop whose exit
#                test sits in the middle
#                20 6 4
#
# usage: pwsh -File tests/flow.ps1 [-Icd <vk_swiftshader_icd.json>]
param(
    [string]$Configuration = "debug",
    [string]$Icd = ""
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
$bin = Join-Path $root "bin\$Configuration"
$compiler = Join-Path $bin "shader-recomp.exe"
$runner = Join-Path $bin "SR.VkRun.exe"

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

$cases = @(
    @{ Name = "controlflow"; Expected = @("1003", "106"); Stage = "compute" },
    @{ Name = "flow2"; Expected = @("20", "6", "4"); Stage = "compute" }
)

$failures = 0
foreach ($case in $cases) {
    $fixture = Join-Path $here "corpus/gfx1030/$($case.Name).hsaco"
    if (-not (Test-Path $fixture)) {
        Write-Host "SKIP $($case.Name): fixture not present"
        continue
    }
    $module = Join-Path $env:TEMP "sr_flow_$($case.Name).spv"
    & $compiler --arch gfx1030 --stage $case.Stage --test-abi --spirv $module $fixture *> $null
    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAIL $($case.Name): did not translate"
        $failures++
        continue
    }
    $output = & $runner $module $case.Expected.Count 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAIL $($case.Name): did not run: $output"
        $failures++
        continue
    }
    $words = @((($output -split '\s+') | Where-Object { $_ -match '^\d+$' }))
    $matches = $words.Count -ge $case.Expected.Count
    for ($i = 0; $matches -and $i -lt $case.Expected.Count; ++$i) {
        if ($words[$i] -ne $case.Expected[$i]) { $matches = $false }
    }
    if (-not $matches) {
        Write-Host "FAIL $($case.Name): expected '$($case.Expected -join ' ')', got '$($words -join ' ')'"
        $failures++
    }
    else {
        Write-Host "PASS $($case.Name): $($words -join ' ')"
    }
}

if ($failures -gt 0) { exit 1 }
Write-Host "PASS: control flow and data flow agree with the source on the software device"
