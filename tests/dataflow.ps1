# Data-flow checks: the words a shader stores must be the words the interpreter
# computes for the same module.
#
# The oracle is the IL interpreter, not a hand-copied table: `--interpret` prints
# the buffer the model built, and the device run prints the buffer the dispatch
# wrote. Every fixture here stores a value that does not depend on which lane wins
# - the same immediate to every lane, or a value derived from the compiled-in
# operand - so the two must agree word for word. A fixture with a racing atomic is
# deliberately absent: there the model's single invocation cannot match a
# workgroup.
#
# usage: pwsh -File tests/dataflow.ps1 [-Icd <vk_swiftshader_icd.json>]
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
    @{ Name = "buffernarrow"; Words = 4; Options = @("--user-data-push", "4", "--buffer-abi", "ssbo") },
    @{ Name = "bufferwide"; Words = 16; Options = @("--user-data-push", "4", "--buffer-abi", "ssbo") },
    @{ Name = "typedmubuf"; Words = 8; Options = @("--user-data-push", "5", "--buffer-format", "56", "--buffer-abi", "ssbo") },
    @{ Name = "typedbufd16"; Words = 4; Options = @("--user-data-push", "5", "--buffer-format", "29", "--buffer-abi", "ssbo") },
    @{ Name = "typedbufd16hi"; Words = 4; Options = @("--user-data-push", "5", "--buffer-format", "29", "--buffer-abi", "ssbo") },
    @{ Name = "tbufferstore"; Words = 8; Options = @("--user-data-push", "4", "--buffer-abi", "ssbo") },
    # The user-data path: the shader reads the pushed block and stores arithmetic
    # on it, so the values have to reach both the model and the dispatch.
    @{ Name = "userdatavalues"; Words = 4; Push = "7,9,256,74565"
       Options = @("--user-data-push", "4", "--user-data", "7,9,256,74565") }
)

$failures = 0
foreach ($case in $cases) {
    $fixture = Join-Path $here "corpus/gfx1030/$($case.Name).hsaco"
    if (-not (Test-Path $fixture)) {
        Write-Host "SKIP $($case.Name): fixture not present"
        continue
    }

    $module = Join-Path $env:TEMP "sr_flow_$($case.Name).spv"
    $translate = @("--arch", "gfx1030", "--stage", "compute", "--test-abi", "--interpret",
                   "--spirv", $module) + $case.Options + @($fixture)
    $translated = & $compiler @translate 2>&1
    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAIL $($case.Name): did not translate: $($translated | Select-Object -First 1)"
        $failures++
        continue
    }

    # The model's buffer: `buffer: 0=value 1=value ...`, absent indices being zero.
    $model = @{}
    $modelLine = ($translated | Where-Object { $_ -like "buffer:*" } | Select-Object -First 1)
    if ($null -eq $modelLine) {
        Write-Host "FAIL $($case.Name): the interpreter printed no buffer"
        $failures++
        continue
    }
    foreach ($pair in ($modelLine.Substring(7).Trim() -split '\s+')) {
        if ($pair -match '^(\d+)=(\d+)$') { $model[[int]$Matches[1]] = [uint64]$Matches[2] }
    }

    $runArguments = @($module, $case.Words)
    if ($case.ContainsKey("Push")) { $runArguments += @("--push", $case.Push) }
    $output = & $runner @runArguments 2>$null
    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAIL $($case.Name): did not run: $output"
        $failures++
        continue
    }
    $words = @((($output -split '\s+') | Where-Object { $_ -match '^\d+$' }))
    if ($words.Count -lt $case.Words) {
        Write-Host "FAIL $($case.Name): expected $($case.Words) words, got $($words.Count)"
        $failures++
        continue
    }

    $mismatches = @()
    for ($index = 0; $index -lt $case.Words; ++$index) {
        $expected = if ($model.ContainsKey($index)) { $model[$index] } else { 0 }
        if ([uint64]$words[$index] -ne $expected) {
            $mismatches += "$index device=$($words[$index]) model=$expected"
        }
    }
    if ($mismatches.Count -gt 0) {
        Write-Host "FAIL $($case.Name): $($mismatches -join '; ')"
        $failures++
    }
    else {
        Write-Host "PASS $($case.Name): $($case.Words) words agree with the interpreter"
    }
}

if ($failures -gt 0) { exit 1 }
Write-Host "PASS: every data-flow fixture stores what the interpreter computes"
