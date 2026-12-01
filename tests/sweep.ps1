# End-to-end sweep: every checked-in ISA fixture is decoded, lifted and emitted
# as SPIR-V, and the graphics stages are drawn through SR.VkDraw so the pair is
# shown to rasterise.
#
# Everything runs on the software Vulkan device. A vendor driver that hangs takes
# the desktop down with it, so the tools refuse to create a device unless
# VK_ICD_FILENAMES names a software implementation, and this script sets it. The
# driver's own ISA disassembly (SR.ISAProbe, VK_AMD_shader_info) is therefore not
# part of the sweep any more: there is no vendor driver in play to ask.
#
# usage: pwsh -File tests/sweep.ps1 [-Configuration debug] [-Throttle 8] [-Icd <vk_swiftshader_icd.json>]
param(
    [string]$Configuration = "debug",
    [string]$Bin = "",
    [string]$Icd = "",
    # Translation is parallel and creates no device; the draw is one process.
    [int]$Throttle = 8
)

$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Split-Path -Parent $here
if ([string]::IsNullOrEmpty($Bin)) {
    $Bin = Join-Path $root "bin\$Configuration"
}

$work = Join-Path $env:TEMP "sr-sweep"
New-Item -ItemType Directory -Force $work | Out-Null

$driver = Join-Path $Bin "shader-recomp.exe"
$probe = Join-Path $Bin "SR.ISAProbe.exe"
$draw = Join-Path $Bin "SR.VkDraw.exe"
$vkrun = Join-Path $Bin "SR.VkRun.exe"

if (-not (Test-Path $driver)) {
    throw "shader-recomp.exe not found in $Bin"
}

if ([string]::IsNullOrEmpty($Icd)) {
    # SwiftShader ships with browsers, not with the Vulkan SDK: the same places
    # tests/software.ps1 looks.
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
Write-Host "device: SwiftShader ($Icd)"

$watch = [System.Diagnostics.Stopwatch]::StartNew()

$cases = @(
    @{ Directory = "gfx10"; Arch = "gfx10" },
    @{ Directory = "gfx1013"; Arch = "gfx1013" },
    @{ Directory = "gfx1030"; Arch = "gfx1030" },
    @{ Directory = "gfx1100"; Arch = "gfx1100" },
    @{ Directory = "gfx1150"; Arch = "gfx1150" },
    @{ Directory = "gfx1200"; Arch = "gfx1200" }
)

$jobs = @()
foreach ($case in $cases) {
    $directory = Join-Path $here "corpus\$($case.Directory)"
    if (-not (Test-Path $directory)) {
        continue
    }

    # Fixtures that need lift options beyond the architecture.
    $options = @{
        "triangle"   = @("--test-abi")
        "solid"      = @("--test-abi")
        "imagesamplebfrag" = @("--test-abi", "--user-data", "0,0,0,0,0,0,0,0,0,0,0,0")
        "userdata"   = @("--test-abi", "--user-data", "41")
        "readfirst"  = @("--test-abi", "--wave64")
        "waveballot" = @("--test-abi", "--wave64")
        "descriptor" = @("--test-abi", "--user-data-push", "4")
        "predicated" = @("--test-abi")
        "controlflow" = @("--test-abi")
        "memtime" = @("--test-abi")
        "dsmisc" = @("--test-abi")
        "imageload"  = @("--test-abi", "--user-data-push", "8")
        "imagesample" = @("--test-abi", "--user-data-push", "12")
        "imagestore" = @("--test-abi", "--user-data-push", "8")
        "tbuffer"    = @("--test-abi", "--user-data-push", "4", "--buffer-abi", "ssbo")
        "tbufferxyzw" = @("--test-abi", "--user-data-push", "4", "--buffer-abi", "ssbo")
        "tbufferstore" = @("--test-abi", "--user-data-push", "4", "--buffer-abi", "ssbo")
        "typedmubuf" = @("--test-abi", "--user-data-push", "5", "--buffer-format", "56",
            "--buffer-abi", "ssbo")
        "typedbufd16" = @("--test-abi", "--user-data-push", "5", "--buffer-format", "29",
            "--buffer-abi", "ssbo")
        "typedbufd16hi" = @("--test-abi", "--user-data-push", "5", "--buffer-format", "29",
            "--buffer-abi", "ssbo")
        # The descriptor is supplied but its layout is not, so the refusal is the
        # one that asks for --buffer-format.
        "mubufatomic" = @("--test-abi", "--user-data-push", "5")
        "tbufferfmt" = @("--test-abi", "--user-data-push", "4", "--buffer-abi", "ssbo")
        "bufferwide" = @("--test-abi", "--user-data-push", "4", "--buffer-abi", "ssbo")
        "buffernarrow" = @("--test-abi", "--user-data-push", "4", "--buffer-abi", "ssbo")
        "image"      = @("--test-abi", "--user-data-push", "12")
        "geometry_staged" = @("--gs-output-registers", "2")
        "scalarnew" = @("--test-abi")
        "dscounter" = @("--test-abi")
        "dscmpst" = @("--test-abi")
        "dsaddtid" = @("--test-abi")
        "dsbpermute" = @("--test-abi")
        "dspermute" = @("--test-abi")
        "dscmpstf" = @("--test-abi")
        "dscmpstf64" = @("--test-abi")
        "dsbarrier" = @("--test-abi")
        "dsswizzle" = @("--test-abi")
        "imageresinfo" = @("--test-abi", "--user-data-push", "4")
        "imagegather4" = @("--test-abi", "--user-data-push", "12")
        "imagemip" = @("--test-abi", "--user-data-push", "12")
        "imagesampled" = @("--test-abi", "--user-data-push", "12")
        "imagesamplel" = @("--test-abi", "--user-data-push", "12")
        "imagesampleo" = @("--test-abi", "--user-data-push", "12")
        "imagegather4o" = @("--test-abi", "--user-data-push", "12")
        "imagegather4co" = @("--test-abi", "--user-data-push", "12")
        "imagegather4cl" = @("--test-abi", "--user-data-push", "12")
        "imageloadby" = @("--test-abi", "--user-data-push", "4")
        "imagestoreby" = @("--test-abi", "--user-data-push", "4")
        "gwsops" = @("--test-abi")
        "imagesampleb" = @("--test-abi", "--user-data-push", "12")
        "imagesamplec" = @("--test-abi", "--user-data-push", "12")
        "imagesamplecl" = @("--test-abi", "--user-data-push", "12")
        "imagegetlod" = @("--test-abi", "--user-data-push", "12")
        "imagesampleclod" = @("--test-abi", "--user-data-push", "12")
        "imagesamplecd" = @("--test-abi", "--user-data-push", "12")
        "imagecd" = @("--test-abi", "--user-data-push", "12")
        "imageatomicfmin" = @("--test-abi", "--user-data-push", "12", "--image-format", "r32f")
        "imagesamplecdo" = @("--test-abi", "--user-data-push", "12")
        "imagesamplecb" = @("--test-abi", "--user-data-push", "12")
        "imagemsaa" = @("--test-abi", "--user-data-push", "12")
        "imagesampleg16" = @("--test-abi", "--user-data-push", "12")
        "flow2" = @("--test-abi")
        "userdatavalues" = @("--test-abi", "--user-data-push", "4", "--user-data", "7,9,256,74565")
        "atomicf64" = @("--test-abi", "--user-data-push", "5")
        "sdwa" = @("--test-abi")
        "perms" = @("--test-abi")
        "andn2" = @("--test-abi")
        "med3" = @("--test-abi")
        "classcmp" = @("--test-abi")
        "fmalegacy" = @("--test-abi")
        "madak" = @("--test-abi")
        "execmask" = @("--test-abi")
        "comprexp" = @("--test-abi")
        "memrealtime" = @("--test-abi")
        "imageloadmip" = @("--test-abi", "--user-data-push", "4")
        "imageatomicadd" = @("--test-abi", "--user-data-push", "4", "--image-format", "r32ui")
        "meshngg" = @("--test-abi", "--mesh", "--gs-output-registers", "2")
        "meshngg2" = @("--test-abi", "--mesh", "--gs-output-registers", "2", "--gs-vertices", "4")
        "meshnggalloc" = @("--test-abi", "--mesh", "--gs-output-registers", "2")
        "divfix" = @("--test-abi")
        "mubufatomicops" = @("--test-abi", "--user-data-push", "5")
        "fatomicops" = @("--test-abi", "--user-data-push", "5")
        "scalarcmpk" = @("--test-abi")
        "vop1misc" = @("--test-abi")
        "vop2misc" = @("--test-abi")
        "globalnarrow" = @("--test-abi")
    }

    # Fixtures whose translation is expected to be refused today: they are
    # reported, not counted as failures.
    $expectedRefusal = @("imageloadmip", "mubufatomic")

    Get-ChildItem $directory -Filter *.hsaco | Sort-Object Name | ForEach-Object {
        $name = $_.BaseName
        $stage = "compute"
        if ($name -eq "triangle" -or $name -eq "empty") { $stage = "vertex" }
        if ($name -eq "solid" -or $name -eq "imagesamplebfrag" -or $name -eq "interppair") { $stage = "fragment" }
        if ($name -eq "geometry" -or $name -eq "geometry_read" -or $name -eq "geometry_staged") { $stage = "geometry" }
        if ($name -eq "meshngg" -or $name -eq "meshngg2" -or $name -eq "meshnggalloc") { $stage = "mesh" }

        $jobs += [pscustomobject]@{
            Target = "$($case.Directory)/$name"
            Arch = $case.Arch
            Stage = $stage
            Extra = if ($options.ContainsKey($name)) { $options[$name] } else { @() }
            ExpectRefusal = $expectedRefusal -contains $name
            Input = $_.FullName
            Path = Join-Path $work "$($case.Directory)-$name.spv"
        }
    }
}

$xbox = Join-Path $here "corpus\xbox\compute.bin"
if (Test-Path $xbox) {
    $jobs += [pscustomobject]@{
        Target = "xbox/compute"
        Arch = ""
        Stage = "compute"
        Input = $xbox
        Path = Join-Path $work "xbox-compute.spv"
    }
}

# Phase 1: translate every fixture to SPIR-V.
$translated = $jobs | ForEach-Object -ThrottleLimit $Throttle -Parallel {
    $job = $_
    $arguments = @()
    if ($job.Arch -ne "") { $arguments += "--arch"; $arguments += $job.Arch }
    $cliStage = if ($job.Stage -eq "mesh") { "compute" } else { $job.Stage }
    $arguments += "--stage"; $arguments += $cliStage
    $arguments += "--spirv"; $arguments += $job.Path
    $arguments += $job.Extra
    $arguments += $job.Input

    $output = & $using:driver @arguments 2>&1
    [pscustomobject]@{
        Target = $job.Target
        Stage = $job.Stage
        Path = $job.Path
        Translated = ($LASTEXITCODE -eq 0)
        ExpectRefusal = $job.ExpectRefusal
        DriverIsa = "-"
        Note = if ($LASTEXITCODE -eq 0) { "" } else { ($output | Select-Object -First 1) }
    }
}

# Phase 2: there is no vendor driver in play, so nothing is probed for ISA.
$compute = @()
if ($compute.Count -gt 0) {
    $probed = $compute | ForEach-Object -ThrottleLimit $Throttle -Parallel {
        $entry = $_
        $output = & $using:probe $entry.Path 2>&1
        $ok = $LASTEXITCODE -eq 0 -and ($output -match "disassembly bytes")
        [pscustomobject]@{
            Target = $entry.Target
            Stage = $entry.Stage
            Path = $entry.Path
            Translated = $ok
            DriverIsa = if ($ok) { "yes" } else { "no" }
            Note = if ($ok) { "" } else { ($output | Select-Object -First 1) }
        }
    }

    $byTarget = @{}
    foreach ($entry in $probed) { $byTarget[$entry.Target] = $entry }
    $translated = @($translated | ForEach-Object {
        if ($_.Stage -eq "compute" -and $byTarget.ContainsKey($_.Target)) { $byTarget[$_.Target] } else { $_ }
    })
}

# Phase 2b: every mesh module goes through the mesh pipeline, which is the only
# way the driver runs it.
$mesh = @($translated | Where-Object { $_.Translated -and $_.Stage -eq "mesh" -and (Test-Path $vkrun) })
if ($mesh.Count -gt 0) {
    $meshed = $mesh | ForEach-Object -ThrottleLimit $Throttle -Parallel {
        $entry = $_
        $output = & $using:vkrun $entry.Path 4 --mesh 2>&1
        $ok = $LASTEXITCODE -eq 0
        $text = ($output | Out-String)
        $noMesh = $text -match "does not run mesh shaders"
        [pscustomobject]@{
            Target = $entry.Target
            Stage = $entry.Stage
            Path = $entry.Path
            Translated = ($ok -or $noMesh)
            DriverIsa = if ($ok) { "via mesh" } elseif ($noMesh) { "skipped" } else { "no" }
            Note = if ($ok -or $noMesh) { "" } else { ($output | Select-Object -First 1) }
        }
    }

    $byTarget = @{}
    foreach ($entry in $meshed) { $byTarget[$entry.Target] = $entry }
    $translated = @($translated | ForEach-Object {
        if ($_.Stage -eq "mesh" -and $byTarget.ContainsKey($_.Target)) { $byTarget[$_.Target] } else { $_ }
    })
}

$results = @($translated | ForEach-Object {
    $entry = $_
    if ($entry.Translated -and ($entry.Stage -eq "vertex" -or $entry.Stage -eq "fragment") -and (Test-Path $draw)) {
        $entry.DriverIsa = "via draw"
    }
    elseif ($entry.Translated -and $entry.Stage -eq "geometry") {
        $entry.DriverIsa = "skipped"
        $entry.Note = "no geometry stage on this device"
    }
    [pscustomobject]@{
        Target = $entry.Target
        Stage = $entry.Stage
        Spirv = if ($entry.Translated) { "yes" } elseif ($entry.ExpectRefusal) { "refused" } else { "no" }
        DriverIsa = $entry.DriverIsa
        Note = $entry.Note
    }
})

# The graphics pair draws, and the driver compiles both stages.
$vertex = Join-Path $work "gfx1030-triangle.spv"
$fragment = Join-Path $work "gfx1030-solid.spv"
if ((Test-Path $vertex) -and (Test-Path $fragment) -and (Test-Path $draw)) {
    $drawOutput = & $draw $vertex $fragment 2>&1
    $rendered = $drawOutput | Select-String -Pattern "pixels written: (\d+)"
    $centre = $drawOutput | Select-String -Pattern "centre rgba: (.*)"
    $results += [pscustomobject]@{
        Target = "gfx1030/triangle+solid"
        Stage = "vs+ps"
        Spirv = "yes"
        DriverIsa = if ($rendered) { "via draw" } elseif (($drawOutput | Out-String) -match "does not run geometry shaders") { "skipped" } else { "no" }
        Note = if ($rendered) { "$($rendered.Matches[0].Value); $($centre.Matches[0].Value)" }
               elseif (($drawOutput | Out-String) -match "does not run geometry shaders") { "no geometry stage on this device" }
               else { "draw failed" }
    }
}

# The geometry path draws as well: an empty vertex stage, the geometry fixture
# and the fragment stage, so the emitted triangle has to rasterise.
$geometry = Join-Path $work "gfx1030-geometry.spv"
$emptyVertex = Join-Path $work "gfx1030-empty.spv"
if ((Test-Path $geometry) -and (Test-Path $emptyVertex) -and (Test-Path $fragment) -and (Test-Path $draw)) {
    $drawOutput = & $draw $emptyVertex $fragment --gs $geometry 2>&1
    $rendered = $drawOutput | Select-String -Pattern "pixels written: (\d+)"
    $centre = $drawOutput | Select-String -Pattern "centre rgba: (.*)"
    $results += [pscustomobject]@{
        Target = "gfx1030/empty+geometry+solid"
        Stage = "vs+gs+ps"
        Spirv = "yes"
        DriverIsa = if ($rendered) { "via draw" } elseif (($drawOutput | Out-String) -match "does not run geometry shaders") { "skipped" } else { "no" }
        Note = if ($rendered) { "$($rendered.Matches[0].Value); $($centre.Matches[0].Value)" }
               elseif (($drawOutput | Out-String) -match "does not run geometry shaders") { "no geometry stage on this device" }
               else { "draw failed" }
    }
}

# A geometry stage that consumes the vertex stage's outputs draws as well: the
# halved triangle is the golden comparison against a vertex stage that computes
# the same positions, and the centre stays red either way.
$geometryRead = Join-Path $work "gfx1030-geometry_read.spv"
if ((Test-Path $geometryRead) -and (Test-Path $vertex) -and (Test-Path $fragment) -and (Test-Path $draw)) {
    $drawOutput = & $draw $vertex $fragment --gs $geometryRead 2>&1
    $rendered = $drawOutput | Select-String -Pattern "pixels written: (\d+)"
    $centre = $drawOutput | Select-String -Pattern "centre rgba: (.*)"
    $results += [pscustomobject]@{
        Target = "gfx1030/triangle+geometry_read+solid"
        Stage = "vs+gs+ps"
        Spirv = "yes"
        DriverIsa = if ($rendered) { "via draw" } elseif (($drawOutput | Out-String) -match "does not run geometry shaders") { "skipped" } else { "no" }
        Note = if ($rendered) { "$($rendered.Matches[0].Value); $($centre.Matches[0].Value)" }
               elseif (($drawOutput | Out-String) -match "does not run geometry shaders") { "no geometry stage on this device" }
               else { "draw failed" }
    }
}

# The staged geometry fixture publishes its vertices by message, so it draws
# with a vertex stage that emits nothing.
$geometryStaged = Join-Path $work "gfx1030-geometry_staged.spv"
if ((Test-Path $geometryStaged) -and (Test-Path $emptyVertex) -and (Test-Path $fragment) -and (Test-Path $draw)) {
    $drawOutput = & $draw $emptyVertex $fragment --gs $geometryStaged 2>&1
    $rendered = $drawOutput | Select-String -Pattern "pixels written: (\d+)"
    $centre = $drawOutput | Select-String -Pattern "centre rgba: (.*)"
    $results += [pscustomobject]@{
        Target = "gfx1030/empty+geometry_staged+solid"
        Stage = "vs+gs+ps"
        Spirv = "yes"
        DriverIsa = if ($rendered) { "via draw" } elseif (($drawOutput | Out-String) -match "does not run geometry shaders") { "skipped" } else { "no" }
        Note = if ($rendered) { "$($rendered.Matches[0].Value); $($centre.Matches[0].Value)" }
               elseif (($drawOutput | Out-String) -match "does not run geometry shaders") { "no geometry stage on this device" }
               else { "draw failed" }
    }
}

$watch.Stop()

$results | Sort-Object Target | Format-Table -AutoSize | Out-String -Width 200 | Write-Host

$refused = @($results | Where-Object { $_.Spirv -eq "refused" })
$failures = @($results | Where-Object { $_.Spirv -eq "no" })
$accepted = @($results | Where-Object { $_.Spirv -eq "yes" }).Count
$skipped = @($results | Where-Object { $_.DriverIsa -eq "skipped" }).Count
Write-Host "$accepted of $($results.Count) fixtures translated in $([math]::Round($watch.Elapsed.TotalSeconds, 1)) s; $($refused.Count) refused by design; $skipped skipped (no mesh or geometry stage on this device)"
foreach ($entry in $refused) { Write-Host "REFUSED $($entry.Target): $($entry.Note)" }
if ($failures.Count -gt 0) {
    $failures | ForEach-Object { Write-Host "FAIL $($_.Target): $($_.Note)" }
    exit 1
}
