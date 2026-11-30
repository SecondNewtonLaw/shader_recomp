# Proves that an explicit level reaches the sample, which needs an image whose
# levels differ: SR.VkRun's sampled image holds 1..16 in level 0 and 101..104 in
# level 1, and its sampler clamps the level to [0, 2] so a wrong lift cannot be
# hidden by the sampler.
#
# gfx1030/imagesamplel samples texel (0,0) at level 1 and then through
# image_sample_lz, which asks for level zero. The three stored words must be
# 101.0, 102.0 and 1.0 - if the level operand were dropped, the first two would
# be 1.0 and 2.0 like the last one.
$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$vkrun = Join-Path $root "bin/debug/SR.VkRun.exe"
$compiler = Join-Path $root "bin/debug/shader-recomp.exe"
$fixture = Join-Path $root "tests/corpus/gfx1030/imagesamplel.hsaco"
$translated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagesamplel.spv"

& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $translated $fixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the explicit level fixture did not translate"
    exit 1
}

$run = & $vkrun $translated 3 --vsharp 0 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the explicit level fixture did not run: $run"
    exit 1
}
$words = @((($run -split '\s+') | Where-Object { $_ -match '^\d+$' }))

# 101.0f, 102.0f, 1.0f.
$expected = @(1120534528, 1120665600, 1065353216)
for ($i = 0; $i -lt $expected.Count; ++$i) {
    $actual = if ($i -lt $words.Count) { $words[$i] } else { "<missing>" }
    if ($actual -ne "$($expected[$i])") {
        Write-Host "FAIL: dword ${i}: expected $($expected[$i]), got $actual"
        Write-Host "      device: $($words -join ' ')"
        exit 1
    }
}

Write-Host "PASS: level 1 sampled through image_sample_l (101, 102) and level 0 through image_sample_lz (1)"

# image_sample_b adds its bias to the level the implementation computes. A
# compute invocation has no cross-invocation derivative, so the computed level is
# zero and bias 1.0 must reach level 1 while the plain sample beside it stays at
# level 0.
$biasFixture = Join-Path $root "tests/corpus/gfx1030/imagesampleb.hsaco"
$biasTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagesampleb.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $biasTranslated $biasFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the biased sample fixture did not translate"
    exit 1
}
$biasRun = & $vkrun $biasTranslated 3 --vsharp 0 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the biased sample fixture did not run: $biasRun"
    exit 1
}
$biasWords = @((($biasRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
for ($i = 0; $i -lt $expected.Count; ++$i) {
    $actual = if ($i -lt $biasWords.Count) { $biasWords[$i] } else { "<missing>" }
    if ($actual -ne "$($expected[$i])") {
        Write-Host "FAIL: biased dword ${i}: expected $($expected[$i]), got $actual"
        Write-Host "      device: $($biasWords -join ' ')"
        exit 1
    }
}

Write-Host "PASS: image_sample_b with bias 1.0 selected level 1 (101, 102) while the plain sample stayed at level 0 (1)"

# image_sample_c compares a depth reference against the sampled texel through the
# harness comparison sampler. The depth surface holds 0.5, so 0.25 must compare
# true and 0.75 false: a dropped reference would return one value twice.
$compareFixture = Join-Path $root "tests/corpus/gfx1030/imagesamplec.hsaco"
$compareTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagesamplec.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $compareTranslated $compareFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the comparison sample fixture did not translate"
    exit 1
}
$compareRun = & $vkrun $compareTranslated 2 --vsharp 0 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the comparison sample fixture did not run: $compareRun"
    exit 1
}
$compareWords = @((($compareRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($compareWords.Count -lt 2 -or $compareWords[0] -ne "1065353216" -or $compareWords[1] -ne "0") {
    Write-Host "FAIL: expected 1.0 then 0.0 (1065353216 0), got '$($compareWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_sample_c compared 0.25 below the 0.5 surface (1.0) and 0.75 above it (0.0)"

# image_sample_c_l picks the level it compares. The surface holds 0.5 in level 0
# and 0.9 in level 1, so a reference of 0.7 is false at level 0 and true at
# level 1: a lift that ignored the level would return one value twice.
$levelFixture = Join-Path $root "tests/corpus/gfx1030/imagesampleclod.hsaco"
$levelTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagesampleclod.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $levelTranslated $levelFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the comparison level fixture did not translate"
    exit 1
}
$levelRun = & $vkrun $levelTranslated 2 --vsharp 0 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the comparison level fixture did not run: $levelRun"
    exit 1
}
$levelWords = @((($levelRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($levelWords.Count -lt 2 -or $levelWords[0] -ne "1065353216" -or $levelWords[1] -ne "0") {
    Write-Host "FAIL: expected level 1 true then level 0 false (1065353216 0), got '$($levelWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_sample_c_l compared the same 0.7 reference as true at level 1 (0.9) and false at level 0 (0.5)"

# image_sample_c_d picks the level from its gradient pair. A gradient of 0.5
# texels per unit over a 4x4 level 0 is LOD 1 (the 0.9 surface), zero gradients
# stay at level 0 (0.5), and the same reference of 0.7 flips between them.
$gradientFixture = Join-Path $root "tests/corpus/gfx1030/imagesamplecd.hsaco"
$gradientTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagesamplecd.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $gradientTranslated $gradientFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the comparison gradient fixture did not translate"
    exit 1
}
$gradientRun = & $vkrun $gradientTranslated 2 --vsharp 0 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the comparison gradient fixture did not run: $gradientRun"
    exit 1
}
$gradientWords = @((($gradientRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($gradientWords.Count -lt 2 -or $gradientWords[0] -ne "1065353216" -or $gradientWords[1] -ne "0") {
    Write-Host "FAIL: expected gradient LOD 1 true then zero gradient false (1065353216 0), got '$($gradientWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_sample_c_d let the gradient select level 1 (true) and level 0 (false) for one reference"

# A coarse-derivative sample carries its gradients in the address block, so the
# level is the option's business: 0.5 texels per unit over the 4x4 level 0 is
# LOD 1 (red 101), a zero gradient stays at level 0 (red 1), and the `_g16` form
# packs the same pair as two halves per dword.
$cdFixture = Join-Path $root "tests/corpus/gfx1030/imagecd.hsaco"
$cdTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagecd.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $cdTranslated $cdFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the coarse-derivative fixture did not translate"
    exit 1
}
$cdRun = & $vkrun $cdTranslated 4 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the coarse-derivative fixture did not run: $cdRun"
    exit 1
}
$cdWords = @((($cdRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($cdWords.Count -lt 4 -or $cdWords[0] -ne "1120534528" -or $cdWords[1] -ne "1120534528" -or
    $cdWords[2] -ne "1065353216" -or $cdWords[3] -ne "1120534528") {
    Write-Host "FAIL: expected 101.0, 101.0, 1.0, 101.0 for the four coarse-derivative samples, got '$($cdWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_sample_cd, its _g16 spelling and its _o spelling all let the gradient select level 1 (101.0), and a zero gradient stayed at level 0 (1.0)"

# image_sample_c_d_o puts a user offset before the coordinates; a lift that read
# the gradient from the coordinates' first dword, or dropped it, would compare at
# level 0 twice and answer false twice.
$cdoFixture = Join-Path $root "tests/corpus/gfx1030/imagesamplecdo.hsaco"
$cdoTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagesamplecdo.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $cdoTranslated $cdoFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the offset comparison gradient fixture did not translate"
    exit 1
}
$cdoRun = & $vkrun $cdoTranslated 2 --vsharp 0 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the offset comparison gradient fixture did not run: $cdoRun"
    exit 1
}
$cdoWords = @((($cdoRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($cdoWords.Count -lt 2 -or $cdoWords[0] -ne "1065353216" -or $cdoWords[1] -ne "0") {
    Write-Host "FAIL: expected gradient LOD 1 true then zero gradient false (1065353216 0), got '$($cdoWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_sample_c_d_o read its offset, reference and gradient pair and flipped the comparison with the level"

# image_atomic_fmin/fmax on an R32_SFLOAT storage surface. The texel starts at
# 2.0, so the 2.5 minimum leaves it and returns 2.0, the 4.0 maximum raises it,
# and the 3.0 minimum lowers it to 3.0. A whole workgroup runs the three
# operations on the same texel, and each lane's last operation is the 3.0
# minimum, so the final texel is 3.0 only if the maximum really wrote 4.0.
$fatomicFixture = Join-Path $root "tests/corpus/gfx1030/imageatomicfmin.hsaco"
$fatomicTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imageatomicfmin.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --image-format r32f --spirv $fatomicTranslated $fatomicFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the float image atomic fixture did not translate"
    exit 1
}
$fatomicRun = & $vkrun $fatomicTranslated 1 --storage r32f --image-init 1073741824 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the float image atomic fixture did not run: $fatomicRun"
    exit 1
}
$fatomicWords = @((($fatomicRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($fatomicWords.Count -lt 2 -or $fatomicWords[0] -ne "1073741824" -or $fatomicWords[1] -ne "1077936128") {
    Write-Host "FAIL: expected the minimum to return 2.0 (1073741824) and the texel to end at 3.0 (1077936128), got '$($fatomicWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_atomic_fmin returned 2.0 for a 2.5 minimum, and a 4.0 maximum followed by a 3.0 minimum left the texel at 3.0"
