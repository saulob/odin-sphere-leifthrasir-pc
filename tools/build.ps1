<#
.SYNOPSIS
  Builds odin_sphere_leifthrasir.exe incrementally (MSYS2 CLANG64, CMake + Ninja). -Run launches it.
.DESCRIPTION
  Reuses what is current and updates only what is stale: the video core dependencies (gpu\deps.txt), the pinned ANGLE
  runtime (gpu\angle-runtime.txt, cached in cache\deps), the CMake configuration and, once the game is installed, the
  boot image of the active prepared build. Every DLL the game loads ends up beside it, ANGLE's included. The development
  configuration is RelWithDebInfo (-O2 -g -DNDEBUG) in build\cmake\clang64; -Release builds CMake's Release
  configuration in build\cmake\clang64-release, the one tools\package.ps1 packages. The game is installed from the
  launcher (Play page, Install game...), as in a release.

  The build is a validation run: build\logs\validation\run_NNN holds validation.log, build.log, summary.txt,
  summary.json and one log per step in suites\; latest\ holds the newest summary.txt and validation.log.
.PARAMETER Release
  Builds the Release configuration in build\cmake\clang64-release instead.
.PARAMETER Version
  The prepared build whose boot image to update (default: the active one, game\prepared\CUSA05083-1.00 by default).
.PARAMETER Run
  Launches the loader that was just built and stays attached until the game is closed. The launcher opens first
  when its rules say so (docs\LAUNCHER.md). Every run writes its own build\logs\odin_sphere_leifthrasir_NNN.log, kept
  even with Detailed logging off, and its path is printed when the program ends. The terminal stays concise: the
  complete run output goes to that log only, and an abnormal exit also prints its last lines.
.PARAMETER VerboseRuntime
  With -Run, streams the runtime output live into the terminal as well (it is always in the log).
.PARAMETER Clean
  Deletes the configuration's build folder first (the installed game, the boot image and the logs are kept).
.PARAMETER CheckImports
  Diagnostic: with -Run, lists the PS4 imports the runtime lacks instead of running the game (output stays live).
.PARAMETER TimeoutSeconds
  Diagnostic for automated tests only: with -Run, kills the loader after this many seconds (and skips the launcher).
.PARAMETER LoaderArgs
  Extra arguments for odin_sphere_leifthrasir.exe (with -Run).
.PARAMETER Verbose
  Also prints every build log line. The default terminal shows the progress area and the final report.
.EXAMPLE
  .\tools\build.ps1
  .\tools\build.ps1 -Run
  .\tools\build.ps1 -Run -VerboseRuntime
  .\tools\build.ps1 -Release
#>
[CmdletBinding()]
param(
    [switch]$Release,
    [switch]$Run,
    [switch]$Clean,
    [switch]$CheckImports,
    [switch]$VerboseRuntime,
    [string]$Version = '',
    [int]$TimeoutSeconds = 0,
    [Parameter(ValueFromRemainingArguments = $true)][string[]]$LoaderArgs = @()
)

. (Join-Path $PSScriptRoot '_common.ps1')
. (Join-Path $PSScriptRoot '_test_process.ps1')
. (Join-Path $PSScriptRoot '_validation.ps1')
. (Join-Path $PSScriptRoot '_game_run.ps1')
$showVerbose = [bool]($PSBoundParameters.ContainsKey('Verbose') -and $PSBoundParameters['Verbose'])
$VerbosePreference = 'SilentlyContinue'
# Inside another validation run the caller owns the log and the progress display.
$ownRun = -not $env:OSL_VALIDATION_SESSION
$root = $script:RepoRoot
if ($Release) {
    $config = 'Release'
    $buildDir = Join-Path $root 'build\cmake\clang64-release'
} else {
    $config = 'RelWithDebInfo'
    $buildDir = Join-Path $root 'build\cmake\clang64'
}
if (-not $Version) {
    $views = @(Get-ChildItem -LiteralPath (Join-Path $root 'game\prepared') -Directory -ErrorAction SilentlyContinue |
        Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName '.osl_view.json') } |
        ForEach-Object {
            [pscustomobject]@{ Name = $_.Name; Time = (Get-Item -LiteralPath (Join-Path $_.FullName '.osl_view.json')).LastWriteTime }
        } | Sort-Object -Property Time -Descending)
    $Version = if ($views.Count -gt 0) { $views[0].Name } else { 'CUSA05083-1.00' }
}
$loader = Join-Path $buildDir 'bin\odin_sphere_leifthrasir.exe'
$view = Join-Path $root "game\prepared\$Version"
$marker = Join-Path $view '.osl_view.json'
$image = Join-Path $root "build\image\$Version"
$loadExecExit = 30 # odin_sphere_leifthrasir: sceSystemServiceLoadExec ended the process

$imageStamp = Join-Path $image '.osl_image_inputs'

# What the boot image is made from: the installation and the builder's sources (by content).
function Get-ImageInputs {
    $lines = @("installed $((Get-Item -LiteralPath $marker).LastWriteTimeUtc.Ticks)")
    foreach ($source in 'launcher\boot_image.cpp', 'launcher\boot_image.h', 'launcher\game_files.cpp',
        'launcher\game_files.h', 'launcher\game_profile.h') {
        $lines += "$((Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $root $source)).Hash) $source"
    }
    return ($lines -join "`n")
}

# Why the boot image must be rebuilt, or $null when it is current.
function Get-ImageProblem {
    foreach ($name in 'boot.bin', 'image.json') {
        if (-not (Test-Path -LiteralPath (Join-Path $image $name))) { return "no $name yet" }
    }
    if (-not (Test-Path -LiteralPath $imageStamp)) { return 'built without a record of its inputs' }
    if ((Get-Content -LiteralPath $imageStamp -Raw) -cne (Get-ImageInputs)) { return 'the game was installed again or the builder changed' }
    return $null
}

function Invoke-BuildStage([string]$Name, [scriptblock]$Block) {
    if (-not $ownRun) { & $Block; return }
    if (-not (Invoke-ValidationBlock $Name 'Build' $Block)) { exit (Complete-Validation) }
}

$prepare = {
    $script:tc = Resolve-Toolchain 'auto'
    $env:PATH = "$($tc.Bin);$env:PATH"
    Write-Step "Toolchain clang64 ($($tc.Bin)), $config"

    $fetched = @(Sync-GpuDependencies)
    if ($fetched.Count -eq 0) { Write-Step 'Pinned sources (gpu\deps.txt): current' }
    $script:angleRuntime = Sync-AngleRuntime $tc.Bin

    if ($Clean -and (Test-Path -LiteralPath $buildDir)) {
        Write-Step "Cleaning $buildDir"
        Remove-Item -LiteralPath $buildDir -Recurse -Force
    }
    $cache = Join-Path $buildDir 'CMakeCache.txt'
    $configured = (Test-Path -LiteralPath (Join-Path $buildDir 'build.ninja')) -and (Test-Path -LiteralPath $cache) -and
        (Select-String -Path $cache -SimpleMatch "CMAKE_BUILD_TYPE:STRING=$config" -Quiet)
    if (-not $configured) {
        Write-Step 'Configuring'
        & cmake -S $root -B $buildDir -G Ninja "-DCMAKE_BUILD_TYPE=$config" '-DCMAKE_C_COMPILER=clang'
        if ($LASTEXITCODE -ne 0) { Stop-Tool 'CMake configuration failed' }
    }
}

$finish = {
    if (-not (Test-Path -LiteralPath $loader)) { Stop-Tool "Missing $loader" }
    Install-GameRuntime $loader $angleRuntime $tc.Bin

    $imageProblem = if (Test-Path -LiteralPath $marker) { Get-ImageProblem } else { $null }
    if (-not (Test-Path -LiteralPath $marker)) {
        Write-Warn 'The game is not installed yet: start the game and use Install game... on the launcher''s Play page.'
    }
    elseif ($imageProblem) {
        Write-Step "Updating the boot image ($Version): $imageProblem"
        if (Test-Path -LiteralPath $imageStamp) { Remove-Item -LiteralPath $imageStamp }
        # Piping output makes PowerShell wait for the Windows-subsystem boot-image builder.
        & $loader --prepare-image $view $image | ForEach-Object { "$_" }
        if ($LASTEXITCODE -ne 0) { Stop-Tool 'Boot image build failed' }
        [System.IO.File]::WriteAllText($imageStamp, (Get-ImageInputs), [System.Text.Encoding]::ASCII)
    }
    else {
        Write-Step "Boot image ($Version): current"
    }
}

# Ninja re-runs CMake first when a CMake input changed (CMakeLists, gpu\deps.txt, a fetched commit, a patch).
$ninjaArguments = @('-C', $buildDir, 'odin_sphere_leifthrasir')
try {
    if ($ownRun) {
        Start-Validation "Build ($config)" @('Build') 3 $showVerbose
        function Stop-Tool([string]$Text) { throw [System.InvalidOperationException]::new($Text) }
    }
    Invoke-BuildStage 'dependencies' $prepare
    if ($ownRun) {
        $built = Invoke-ValidationStep 'build-game' 'Build' 'ninja' $ninjaArguments $script:ValidationBuildSeconds @{ SharedTemporary = $true }
        if ($built.Status -ne 'passed') { exit (Complete-Validation) }
    }
    else {
        Write-Step 'Building incrementally'
        & ninja @ninjaArguments
        if ($LASTEXITCODE -ne 0) { Stop-Tool 'Build failed' }
    }
    Invoke-BuildStage 'boot-image' $finish
    if ($ownRun) { $null = Complete-Validation }
}
finally {
    if ($script:Validation -and -not $script:Validation.Closed) { $null = Complete-Validation -Interrupted }
}
Write-Host ''
Write-Host "Built $loader" -ForegroundColor Green
if (-not $Run) { exit 0 }

$running = @(Get-Process odin_sphere_leifthrasir -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $loader })
if ($running.Count -gt 0) {
    Write-Warn "odin_sphere_leifthrasir.exe is already running (PID $($running.Id -join ', ')); not launching another copy."
    exit 0
}
# The loader finds the game, the boot image, user\ and build\logs by itself in this tree.
$arguments = @()
if ($CheckImports) { $arguments += '--check-imports' }
if ($TimeoutSeconds -gt 0) { $arguments += '--osl-skip-launcher' }
$arguments += $LoaderArgs
# Detailed logging off would otherwise discard the log of a run that ends cleanly, such as closing the launcher.
$arguments += '--keep-log'
$quiet = -not ($VerboseRuntime -or $CheckImports -or $TimeoutSeconds -gt 0)
$loaderDir = Split-Path $loader -Parent
$logsDir = Get-RuntimeLogsDirectory (Join-Path $root 'build\logs') $loaderDir $arguments
Write-Step 'Starting odin_sphere_leifthrasir.exe'
Write-Host "Runtime logs: $logsDir"
if ($quiet) { Write-Host 'Run output goes to the log only; -VerboseRuntime streams it here.' }
$before = @(Get-RuntimeLogs $logsDir | ForEach-Object { $_.Name })
$started = [DateTime]::UtcNow
$code = $null
try {
    $code = Invoke-GameProcess $loader $arguments $quiet $TimeoutSeconds
    Write-Host "odin_sphere_leifthrasir.exe exit code $code"
    if ($code -eq $loadExecExit) {
        Write-Host ('The game requested sceSystemServiceLoadExec' + $(if ($quiet) { ' (see the runtime log).' } else { ' (see the LoadExec lines above).' }))
    }
}
finally {
    # Also after Ctrl+C.
    $logs = @(Get-RunLogs $logsDir $loaderDir $arguments $before $started)
    foreach ($log in $logs) { Write-Host "Runtime log: $($log.FullName)" }
    if (-not $logs.Count) { Write-Warn "This run wrote no runtime log in $logsDir; -VerboseRuntime shows the program's output." }
    if ($logs.Count -and $quiet -and $null -ne $code -and $code -ne 0 -and $code -ne $loadExecExit) {
        Write-Warn 'Abnormal exit; the last lines of the runtime log:'
        Get-Content -LiteralPath $logs[-1].FullName -Tail 8 -Encoding UTF8 | ForEach-Object { Write-Host "    $_" }
    }
}
exit $code
