# The tools refuse to create a device on a vendor GPU, so this runs on the
# software implementation. A software device that offers no mesh pipeline is a
# skip, not a failure: the modules still translated and validated above it.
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
    Write-Host "no SwiftShader manifest found"
    exit 1
}
$env:VK_DRIVER_FILES = $icd
$env:VK_ICD_FILENAMES = $icd

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$vkrun = Join-Path $root "bin/debug/SR.VkRun.exe"

function Invoke-Probe([string] $name) {
    $module = Join-Path $root "tests/mesh/$name.spv"
    $output = & $vkrun $module 4 --mesh 2>&1
    if ($LASTEXITCODE -ne 0) {
        $text = ($output | Out-String)
        if ($text -match "does not run mesh shaders") {
            Write-Host "SKIP: $name needs a mesh pipeline, which this device does not offer"
            return @()
        }
        Write-Host "FAIL: $name did not run as a mesh shader: $output"
        exit 1
    }
    $words = ($output -split '\s+' | Where-Object { $_ -ne '' })
    return $words
}

# Hand-written probe: no outputs at all, one store of 42.
$probe = Invoke-Probe "meshprobe"
if ($probe.Count -eq 0) {
    Write-Host "SKIP: mesh execution needs a device with VK_EXT_mesh_shader"
    exit 0
}
if ($probe[0] -ne "42") {
    Write-Host "FAIL: meshprobe expected 42, got '$($probe -join ' ')'"
    exit 1
}

# Real output shape: three Position vertices, one triangle index list in the
# Output storage class with PerPrimitiveEXT, and a store of 7 to prove it ran.
$triangle = Invoke-Probe "meshtriangle"
if ($triangle[0] -ne "7") {
    Write-Host "FAIL: meshtriangle expected 7, got '$($triangle -join ' ')'"
    exit 1
}

# The translated fixture: the NGG program lifted with --mesh must become a mesh
# module that the mesh pipeline runs and that still marks the test buffer.
$compiler = Join-Path $root "bin/debug/shader-recomp.exe"
$fixture = Join-Path $root "tests/corpus/gfx1030/meshngg.hsaco"
$translated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_meshngg.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --mesh --gs-output-registers 2 --spirv $translated $fixture *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the mesh fixture did not translate"
    exit 1
}
$output = & $vkrun $translated 4 --mesh 2>&1
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the translated mesh module did not run: $output"
    exit 1
}
$words = ($output -split '\s+' | Where-Object { $_ -ne '' })
if ($words[0] -ne "48879") {
    Write-Host "FAIL: the translated mesh expected 48879 (0xBEEF), got '$($words -join ' ')'"
    exit 1
}

# The same module must be refused on the compute path, which is what shows the
# mesh path is doing the work.
foreach ($name in @("meshprobe", "meshtriangle")) {
    $module = Join-Path $root "tests/mesh/$name.spv"
    & $vkrun $module 4 *> $null
    if ($LASTEXITCODE -eq 0) {
        Write-Host "FAIL: $name must not run on the compute path"
        exit 1
    }
}

# A program that exports four vertices publishes two triangles: the counts come
# from the exports, not from the pipeline. The declared maximum is the staging
# capacity (--gs-vertices 4), which is SPIR-V pipeline state.
$four = Join-Path $root "tests/corpus/gfx1030/meshngg2.hsaco"
$fourTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_meshngg2.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --mesh --gs-output-registers 2 --gs-vertices 4 --spirv $fourTranslated $four *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the four-vertex mesh fixture did not translate"
    exit 1
}
$fourOutput = & $vkrun $fourTranslated 2 --mesh 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the four-vertex mesh module did not run: $fourOutput"
    exit 1
}
$fourWords = @((($fourOutput -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($fourWords[0] -ne "24589") {
    Write-Host "FAIL: the four-vertex mesh expected 24589 (0x600D), got '$($fourWords -join ' ')'"
    exit 1
}

# A program that names its own allocation request sizes the mesh: s3 carries the
# count and MSG_GS_ALLOC_REQ passes it, so no --gs-vertices is needed here.
$alloc = Join-Path $root "tests/corpus/gfx1030/meshnggalloc.hsaco"
$allocTranslated = Join-Path ([System.IO.Path]::GetTempPath()) "sr_meshnggalloc.spv"
& $compiler --arch gfx1030 --stage compute --test-abi --mesh --gs-output-registers 2 --spirv $allocTranslated $alloc *> $null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the allocation request fixture did not translate"
    exit 1
}
$allocOutput = & $vkrun $allocTranslated 2 --mesh 2>$null
if ($LASTEXITCODE -ne 0) {
    Write-Host "FAIL: the allocation request module did not run: $allocOutput"
    exit 1
}
$allocWords = @((($allocOutput -split '\s+') | Where-Object { $_ -match '^\d+$' }))
if ($allocWords[0] -ne "659724") {
    Write-Host "FAIL: the allocation request mesh expected 659724 (0xA110C), got '$($allocWords -join ' ')'"
    exit 1
}

Write-Host "PASS: the mesh pipeline ran the hand-written modules and the translated NGG fixtures"
Write-Host "      (three exports -> one triangle, four exports -> two, and an allocation request sizing itself)"
