$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$vkrun = Join-Path $root "bin/debug/SR.VkRun.exe"

function Invoke-Probe([string] $name) {
    $module = Join-Path $root "tests/mesh/$name.spv"
    $output = & $vkrun $module 4 --mesh 2>&1
    if ($LASTEXITCODE -ne 0) {
        Write-Host "FAIL: $name did not run as a mesh shader: $output"
        exit 1
    }
    $words = ($output -split '\s+' | Where-Object { $_ -ne '' })
    return $words
}

# Hand-written probe: no outputs at all, one store of 42.
$probe = Invoke-Probe "meshprobe"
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

Write-Host "PASS: the mesh pipeline ran the hand-written modules and the translated NGG fixture; the compute path refused them"
