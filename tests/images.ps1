# Proves that an explicit level reaches the sample, which needs an image whose
# levels differ: SR.VkRun's sampled image holds 1..16 in level 0 and 101..104 in
# level 1, and its sampler allows every level up to VK_LOD_CLAMP_NONE so a wrong
# lift cannot be hidden by the sampler.
#
# gfx1030/imagesamplel samples texel (0,0) at level 1 and then through
# image_sample_lz, which asks for level zero. The three stored words must be
# 101.0, 102.0 and 1.0 - if the level operand were dropped, the first two would
# be 1.0 and 2.0 like the last one.
# Everything here runs on the software Vulkan device: the tools refuse to create
# one on a vendor GPU, and a hung driver takes the desktop with it. The manifest
# is the same one tests/software.ps1 uses.
$icd = ""
$candidates = @(
    "$env:LOCALAPPDATA\ms-playwright",
    "$env:ProgramFiles\Google\Chrome\Application",
    "${env:ProgramFiles(x86)}\Microsoft\Edge\Application",
    "${env:ProgramFiles(x86)}\Steam\bin\cef"
) | Where-Object { Test-Path $_ }
foreach ($candidate in $candidates) {
    $found = Get-ChildItem -Path $candidate -Recurse -Filter "vk_swiftshader_icd.json" -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($null -ne $found) { $icd = $found.FullName; break }
}
if ([string]::IsNullOrEmpty($icd) -or -not (Test-Path $icd)) {
    Write-Host "no SwiftShader manifest found; these checks do not run on a vendor GPU"
    exit 1
}
$env:VK_DRIVER_FILES = $icd
$env:VK_ICD_FILENAMES = $icd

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
$cdRun = & $vkrun $cdTranslated 3 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the coarse-derivative fixture did not run: $cdRun"
    exit 1
}
$cdWords = @((($cdRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($cdWords.Count -lt 3 -or $cdWords[0] -ne "1120534528" -or $cdWords[1] -ne "1065353216" -or
    $cdWords[2] -ne "1120534528") {
    Write-Host "FAIL: expected 101.0, 1.0, 101.0 for the three coarse-derivative samples, got '$($cdWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_sample_cd and its _o spelling both let the gradient select level 1 (101.0), and a zero gradient stayed at level 0 (1.0)"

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

# image_sample_c_b carries a reference and a bias. A compute invocation derives
# level zero, so the bias is the explicit level: 1.0 selects the 0.9 surface and
# the 0.7 reference compares true, 0.0 stays at the 0.5 surface and compares
# false. A lift that dropped the bias would answer false twice.
$cbFixture = Join-Path $root "tests/corpus/gfx1030/imagesamplecb.hsaco"
$cbTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagesamplecb.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $cbTranslated $cbFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the comparison bias fixture did not translate"
    exit 1
}
$cbRun = & $vkrun $cbTranslated 2 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the comparison bias fixture did not run: $cbRun"
    exit 1
}
$cbWords = @((($cbRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($cbWords.Count -lt 2 -or $cbWords[0] -ne "1065353216" -or $cbWords[1] -ne "0") {
    Write-Host "FAIL: expected bias 1.0 true then bias 0.0 false (1065353216 0), got '$($cbWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_sample_c_b let a bias of 1.0 select level 1 (true) and a bias of 0.0 stay at level 0 (false)"

# image_msaa_load: IMAGE_LOAD with the 2D_MSAA dimension, four dmask bits asking
# for four samples. The harness binds a 4x multisampled R32f surface cleared to
# 0.5, so each sample read returns that texel; a copy cannot write one sample of a
# multisampled image, so this shows the reads rather than which sample they select.
$msaaFixture = Join-Path $root "tests/corpus/gfx1030/imagemsaa.hsaco"
$msaaTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagemsaa.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $msaaTranslated $msaaFixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the multisampled fixture did not translate"
    exit 1
}
$msaaRun = & $vkrun $msaaTranslated 4 --msaa 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the multisampled fixture did not run: $msaaRun"
    exit 1
}
$msaaWords = @((($msaaRun -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($msaaWords.Count -lt 4 -or $msaaWords[0] -ne "1056964608" -or $msaaWords[1] -ne "1056964608" -or
    $msaaWords[2] -ne "1056964608" -or $msaaWords[3] -ne "1056964608") {
    Write-Host "FAIL: expected four sample reads of 0.5 (1056964608), got '$($msaaWords -join ' ')'"
    exit 1
}

Write-Host "PASS: image_msaa_load read four samples of the multisampled surface through OpImageRead's Sample operand"

# image_sample_d_g16 packs the gradient as two halves per dword: dx.xy in one,
# dy.xy in the next. The same 0.5 texels-per-unit gradient over the 4x4 level 0 is
# LOD 1, so the sample must read a level-1 texel (red 101) like the f32 spelling.
$g16Fixture = Join-Path $root "tests/corpus/gfx1030/imagesampleg16.hsaco"
$g16Translated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_imagesampleg16.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --user-data-push 12 --spirv $g16Translated $g16Fixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the packed-half gradient fixture did not translate"
    exit 1
}
$g16Run = & $vkrun $g16Translated 1 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the packed-half gradient fixture did not run: $g16Run"
    exit 1
}
$g16Words = @((($g16Run -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($g16Words.Count -lt 1 -or $g16Words[0] -ne "1120534528") {
    Write-Host "FAIL: expected the packed gradient to select level 1 (101.0), got '$($g16Words -join ' ')'"
    exit 1
}

Write-Host "PASS: image_sample_d_g16 widened its packed halves into the gradient pair and read level 1 (101.0)"
