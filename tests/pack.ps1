# Title-pack sweep: translate every .dxbc under -Root and tally the outcome.
#
# The pack ships the console's native shaders: a DXBC container whose DXIL part
# carries an XDAT index, an XBCH zlib stream and FSSM machine code. This script
# measures how far each one gets through the pipeline - container, decode, lift,
# SPIR-V - and groups the ones that stop by their diagnostic code, so the next
# instruction to implement is chosen by frequency rather than by guess.
#
# usage: pwsh -File tests/pack.ps1 [-Root <dir>] [-Limit 0] [-Throttle 8]
param(
    [string]$Root = "E:\GTA VI\intermediate\shaders\dxbc",
    [int]$Limit = 0,
    [int]$Throttle = 8,
    [string]$Arch = "gfx1030",
    [string]$Configuration = "debug"
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$repo = Split-Path -Parent $here
$compiler = Join-Path $repo "bin\$Configuration\shader-recomp.exe"

if (-not (Test-Path $Root)) { throw "no pack at $Root" }
$files = @(Get-ChildItem -Path $Root -Filter *.dxbc -File | Sort-Object Name)
if ($files.Count -eq 0) { throw "no .dxbc files under $Root" }
$total = $files.Count
if ($Limit -gt 0 -and $total -gt $Limit) {
    # Even sampling across the sorted list: the pack is grouped by feature prefix,
    # so taking the first N would measure one subsystem.
    $step = [Math]::Ceiling($total / $Limit)
    $picked = @()
    for ($index = 0; $index -lt $total -and $picked.Count -lt $Limit; $index += $step) {
        $picked += $files[$index]
    }
    $files = $picked
}

Write-Host "pack: $Root"
Write-Host "arch: $Arch"
Write-Host "files: $($files.Count) of $((Get-ChildItem -Path $Root -Filter *.dxbc -File).Count)"

$results = $files | ForEach-Object -Parallel {
    $file = $_
    $out = Join-Path $env:TEMP ("sr_pack_" + [guid]::NewGuid().ToString("N") + ".spv")
    $text = & $using:compiler --arch $using:Arch --spirv $out $file.FullName 2>&1 | Out-String
    $code = "SR-NONE"
    if ($text -match 'wrote .*: (\d+) SPIR-V words') {
        $code = "ok $($Matches[1]) words"
    }
    elseif ($text -match 'error\[(SR-[A-Z0-9-]+)\]\s*:?\s*(.*)') {
        $code = $Matches[1]
        $detail = $Matches[2]
        if ($detail -match 'unknown ([a-z0-9]+) opcode (\d+)') {
            $code = "$($Matches[1]) opcode $($Matches[2])"
        }
        elseif ($detail -match 'unknown ([a-z0-9]+) encoding') {
            $code = "$($Matches[1]) encoding"
        }
    }
    Remove-Item $out -ErrorAction SilentlyContinue
    [pscustomobject]@{ Name = $file.Name; Code = $code }
} -ThrottleLimit $Throttle

# Keep the opcode number: "sop1 opcode 3" says which entry to add, and "sop1"
# alone does not.
$groups = $results | Group-Object Code | Sort-Object Count -Descending
Write-Host ""
Write-Host ("{0,6}  {1}" -f "count", "diagnostic")
foreach ($group in $groups) {
    Write-Host ("{0,6}  {1}" -f $group.Count, $group.Name)
}

$ok = @($results | Where-Object { $_.Code -like "ok*" })
Write-Host ""
Write-Host ("translated: {0} of {1}" -f $ok.Count, $results.Count)

$decode = @($results | Where-Object { $_.Code -match 'opcode|encoding' })
if ($decode.Count -gt 0) {
    Write-Host "decode blockers:"
    $decode | Group-Object Code | Sort-Object Count -Descending | Select-Object -First 15 |
        ForEach-Object { Write-Host ("  {0,5}  {1}" -f $_.Count, $_.Name) }
}
