# Buffer atomics, checked on the device at two levels.
#
# 1. tests/atomic/atomicprobe.spv is a hand-written module with a single
#    OpAtomicIAdd on a physical pointer, so it pins the driver's own behaviour
#    separately from anything this project emits: seeded 10, it must leave 15
#    and return 10.
#
# 2. gfx1030/mubufatomicops is a translated shader with two atomic patterns in
#    a shape whose result does not depend on which lane wins a race. The module
#    runs a 32-lane workgroup, so every lane adds 5 to its own dword (dwords
#    0..31 become seed+5), the value each atomic replaced is stored at dword
#    64+lane, and every lane adds 1 to dword 32 (which becomes seed+32). A lane
#    count of 32 is a fact of the module (OpExecutionMode LocalSize), not a
#    property of the harness.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$vkrun = Join-Path $root "bin/debug/SR.VkRun.exe"
$probe = Join-Path $root "tests/atomic/atomicprobe.spv"

# SR.VkRun prints the device address to stderr, so keep only the numeric words.
function Get-Words($text) {
    return @(($text -split '\s+') | Where-Object { $_ -match '^\d+$' })
}

$output = & $vkrun $probe 4 --vsharp 0 --init 10 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the atomic probe did not run: $output"
    exit 1
}
$words = Get-Words $output
if ($words[0] -ne "15" -or $words[1] -ne "10") {
    Write-Host "FAIL: expected memory 15 and returned 10, got '$($words -join ' ')'"
    exit 1
}

# Seed dword 0 with 100, dwords 1..31 with 0, and dword 32 with 1000.
$seed = (@(100) + (@(0) * 31) + @(1000)) -join ','

$fixture = Join-Path $root "tests/corpus/gfx1030/mubufatomicops.hsaco"
$translated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_mubufatomicops.spv"
$compiler = Join-Path $root "bin/debug/shader-recomp.exe"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 5 --spirv $translated $fixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the translated atomic fixture did not compile"
    exit 1
}
$run = & $vkrun $translated 70 --vsharp 0 --init $seed 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the translated atomic fixture did not run: $run"
    exit 1
}
$device = Get-Words $run

# Expected: 100+5 at dword 0, 0+5 in every other lane's word, 1000+32 where the
# lanes contended, and the replaced value (100 for lane 0, 0 for the rest) at
# dword 64+lane.
$expected = @(105)
for ($i = 1; $i -lt 32; ++$i) { $expected += 5 }
$expected += 1032
for ($i = 33; $i -lt 64; ++$i) { $expected += 0 }
$expected += 100
for ($i = 65; $i -lt 70; ++$i) { $expected += 0 }

for ($i = 0; $i -lt $expected.Count; ++$i) {
    $actual = if ($i -lt $device.Count) { $device[$i] } else { "<missing>" }
    if ($actual -ne "$($expected[$i])") {
        Write-Host "FAIL: dword ${i}: expected $($expected[$i]), got $actual"
        Write-Host "      device: $($device -join ' ')"
        exit 1
    }
}

# Float buffer atomics: every lane offers float(lane+1), so fmax over a word
# seeded to 0.0 must end at 32.0 and fmin over a word seeded to 1000.0 at 1.0,
# whatever order the lanes win in.
$floatFixture = Join-Path $root "tests/corpus/gfx1030/fatomicops.hsaco"
$floatTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_fatomicops.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 5 --spirv $floatTranslated $floatFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the float atomic fixture did not translate"
    exit 1
}
$floatSeed = (@(0) + @(1148846080) + (@(0) * 6)) -join ','
$floatRun = & $vkrun $floatTranslated 2 --vsharp 0 --init $floatSeed 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the float atomic fixture did not run: $floatRun"
    exit 1
}
$floatWords = @((($floatRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($floatWords.Count -lt 2 -or $floatWords[0] -ne "1107296256" -or $floatWords[1] -ne "1065353216") {
    Write-Host "FAIL: expected fmax 32.0 then fmin 1.0 (1107296256 1065353216), got '$($floatWords -join ' ')'"
    exit 1
}

Write-Host "PASS: the float buffer atomics left 32.0 where every lane offered its maximum and 1.0 where they offered their minimum"
Write-Host "PASS: the driver's physical-pointer atomic adds and returns correctly (15 10)"
Write-Host "PASS: the translated shader atomically added per lane, summed 32 contended adds"
Write-Host "      (105, 5 x31, 1032) and returned the values it replaced (100 at dword 64)"
