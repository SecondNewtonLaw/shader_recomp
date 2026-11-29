# Proves the harness runs a mesh pipeline: the checked-in MeshEXT module stores
# 42 into the test buffer and announces no vertices or primitives. The same
# module on a compute pipeline must be rejected, which shows the --mesh path is
# what made it run.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$vkrun = Join-Path $root "bin/debug/SR.VkRun.exe"
$module = Join-Path $root "tests/mesh/meshprobe.spv"

$output = & $vkrun $module 4 --mesh 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the mesh pipeline did not run: $output"
    exit 1
}
$words = ($output -split '\s+' | Where-Object { $_ -ne '' })
if ($words.Count -lt 1 -or $words[0] -ne "42") {
    Write-Host "FAIL: expected 42 in the first word, got '$output'"
    exit 1
}

& $vkrun $module 4 *> $null
if ($LASTEXITCODE -eq 0) {
    Write-Host "FAIL: a mesh module must not run on the compute path"
    exit 1
}

Write-Host "PASS: mesh pipeline ran the MeshEXT module and the compute path refused it"
