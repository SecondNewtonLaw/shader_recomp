# Proves the driver's physical-pointer atomic is correct, so a mismatch in a
# translated shader is ours: the module seeds nothing, takes the buffer address
# from the push constants (--vsharp 0), adds 5 atomically and writes the value
# it returned back through a second physical pointer.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$vkrun = Join-Path $root "bin/debug/SR.VkRun.exe"
$probe = Join-Path $root "tests/atomic/atomicprobe.spv"

$output = & $vkrun $probe 4 --vsharp 0 --init 10 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the atomic probe did not run: $output"
    exit 1
}
$words = ($output -split '\s+' | Where-Object { $_ -ne '' })
if ($words[0] -ne "15" -or $words[1] -ne "10") {
    Write-Host "FAIL: expected memory 15 and returned 10, got '$($words -join ' ')'"
    exit 1
}

# The translated fixture is reported next to it: a mismatch here is in our
# emission, not in the driver.
$fixture = Join-Path $root "tests/corpus/gfx1030/mubufatomicops.hsaco"
$translated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_mubufatomicops.spv"
$compiler = Join-Path $root "bin/debug/shader-recomp.exe"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 5 --spirv $translated $fixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the translated atomic fixture did not compile"
    exit 1
}
$translatedWords = ((& $vkrun $translated 4 --vsharp 0 --init 10 2>&1) -split '\s+' | Where-Object { $_ -ne '' })

Write-Host "PASS: the driver's physical-pointer atomic adds and returns correctly (15 10)"
Write-Host "      translated fixture returns: $($translatedWords -join ' ') (expected 10 15 4660 30583)"
