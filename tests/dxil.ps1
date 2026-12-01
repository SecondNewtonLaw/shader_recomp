# DXIL sweep: the two ways this backend produces a container, over the corpus.
#
#   1. emit     - a lifted module goes through LowerToContainer (SR.Backend/DXIL).
#   2. retarget - an existing DXIL container goes through RetargetContainer, which
#                 rewrites the module's triple and rebuilds the container without
#                 touching its IR.
#
# Both paths sign with dxil.dll when it is present, because D3D12 refuses an
# unsigned container; without it the sweep still runs and reports the signing
# refusal (SR-DXIL-030) rather than pretending the container is loadable.
#
# usage: pwsh -File tests/dxil.ps1 [-Configuration debug] [-ShaderModel 60]
param(
    [string]$Configuration = "debug",
    [string]$ShaderModel = "60"
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
$driver = Join-Path $root "bin\$Configuration\shader-recomp.exe"

if (-not (Test-Path $driver)) {
    throw "shader-recomp.exe not found next to $root\bin\$Configuration"
}

$corpus = Join-Path $here "corpus"
$work = Join-Path $env:TEMP "sr-dxil-sweep"
New-Item -ItemType Directory -Force $work | Out-Null
$out = Join-Path $work "out.dxil"

# A refusal is a code and, for the validator, the line that names the construct.
function Get-Reason([string]$text) {
    $code = "other"
    if ($text -match 'error\[(SR-[A-Z0-9]+(?:-[A-Z0-9]+)*-\d+)\]') { $code = $Matches[1] }
    if ($text -match 'error: ([^\r\n]+)') {
        $detail = $Matches[1].Trim()
        if ($detail.Length -gt 64) { $detail = $detail.Substring(0, 64) }
        return "$code $detail"
    }
    return $code
}

function Show-Tally($tally, [string]$label) {
    foreach ($key in ($tally.Keys | Sort-Object { -$tally[$_] } | Select-Object -First 6)) {
        Write-Output ("  {0,4}  {1}" -f $tally[$key], $key)
    }
}

# 1. Emit: lift the machine-code fixtures and ask for a container.
$emitTotal = 0
$emitOk = 0
$emitTally = @{}
foreach ($file in Get-ChildItem (Join-Path $corpus "gfx1030") -Filter *.hsaco | Sort-Object Name) {
    $emitTotal++
    $text = & $driver --arch gfx1030 --stage compute --shader-model $ShaderModel --sign --dxbc $out $file.FullName 2>&1 | Out-String
    if ($text -match 'wrote .*DXIL container') { $emitOk++; continue }
    $reason = Get-Reason $text
    $emitTally[$reason] = 1 + $emitTally[$reason]
}
Write-Output ("emit:     {0} of {1} fixtures produce a signed container" -f $emitOk, $emitTotal)
Show-Tally $emitTally

# 2. Retarget: every checked-in DXIL container, PC and console alike.
$retargetTotal = 0
$retargetOk = 0
$retargetTally = @{}
$console = ""
foreach ($file in Get-ChildItem (Join-Path $corpus "compiled\dxil") -Recurse -Filter *.dxil | Sort-Object FullName) {
    $retargetTotal++
    $text = & $driver --retarget $out $file.FullName 2>&1 | Out-String
    if ($text -match 'wrote .*retargeted DXIL container') { $retargetOk++; continue }
    $reason = Get-Reason $text
    $retargetTally[$reason] = 1 + $retargetTally[$reason]
    if ($file.Name -like "*partitioned*") { $console = $text }
}
Write-Output ("retarget: {0} of {1} containers retarget and sign" -f $retargetOk, $retargetTotal)
Show-Tally $retargetTally

# What the console module is refused for, once the container is no longer the issue.
$named = @($console -split "`n" |
    Where-Object { $_ -match 'xbox\.' } |
    ForEach-Object { ($_ -replace '^.*(error: |note: at )', '').Trim() } |
    Select-Object -Unique)
if ($named.Count -gt 0) {
    Write-Output "console module after the rewrite:"
    foreach ($line in ($named | Select-Object -First 6)) { Write-Output ("  " + $line) }
}
