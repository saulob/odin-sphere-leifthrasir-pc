<#
.SYNOPSIS
  Runs the real tools\build.ps1, run.ps1 and test.ps1 on a throwaway tree: a ninja file that copies osl-run-probe.exe in
  place of the game and of the test programs, and a toolchain preparation that does nothing. No game, launcher or window.
.PARAMETER Probe
  The built osl-run-probe.exe.
#>
param([Parameter(Mandatory = $true)][string]$Probe)

$ErrorActionPreference = 'Stop'
$Root = Split-Path $PSScriptRoot -Parent
. (Join-Path $Root 'tools\_common.ps1')
. (Join-Path $Root 'tools\_test_process.ps1')
$toolchain = Resolve-Toolchain 'auto'
$Probe = (Resolve-Path -LiteralPath $Probe).Path

$checks = 0
$failures = 0
function Check([bool]$Condition, [string]$Text, $Run = $null) {
    $script:checks++
    if ($Condition) { return }
    $script:failures++
    Write-Host "FAIL $Text"
    if ($Run) { Write-Host "  exit $($Run.Code)"; Write-Host $Run.Text }
}

$work = New-TestTempDirectory 'osl-build-script-tests' $Root
$tree = Join-Path $work.Path 'tree'
$utf8 = New-Object Text.UTF8Encoding($false)

function New-Manifest([string]$Folder, [string[]]$Targets, [string[]]$Broken = @()) {
    $null = New-Item -ItemType Directory -Force -Path $Folder
    $lines = @('rule make', "  command = cmd /c copy /y `"$Probe`" `"`$out`" >nul",
        'rule broken', '  command = cmd /c echo main.cpp:3:1: error: simulated compile failure & exit 1')
    foreach ($target in $Targets) {
        $rule = if ($Broken -contains $target) { 'broken' } else { 'make' }
        $lines += "build bin/$target.exe: $rule"
        $lines += "build $target`: phony bin/$target.exe"
    }
    [IO.File]::WriteAllText((Join-Path $Folder 'build.ninja'), ($lines -join "`n") + "`n", $utf8)
}

$updaterTargets = 'osl-update-tests', 'osl-update-network-tests', 'osl-update-helper-tests'
$allTargets = @('odin_sphere_leifthrasir') + $updaterTargets
$debugDir = Join-Path $tree 'build\cmake\clang64'
$releaseDir = Join-Path $tree 'build\cmake\clang64-release'
$logs = Join-Path $tree 'build\logs'
$runs = Join-Path $logs 'validation'

function Get-Names([string]$Folder, [string]$Filter) {
    return @(Get-ChildItem -LiteralPath $Folder -Filter $Filter -ErrorAction SilentlyContinue | Sort-Object Name | ForEach-Object { $_.Name })
}
function Get-Logs { return Get-Names $logs 'odin_sphere_leifthrasir_*.log' }
function Get-Runs { return Get-Names $runs 'run_*' }
function Read-Text([string]$Path) { if (Test-Path -LiteralPath $Path) { return [IO.File]::ReadAllText($Path) }; return '' }
function Get-Log([int]$Number) { return Join-Path $logs ('odin_sphere_leifthrasir_{0:D3}.log' -f $Number) }

function Invoke-Tool([string]$Script, [string]$Arguments = '', [hashtable]$Environment = @{}) {
    $path = (Join-Path $tree "tools\$Script") -replace "'", "''"
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = (Get-Process -Id $PID).Path
    $info.Arguments = ConvertTo-TestArgumentString @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-Command', "& '$path' $Arguments; exit `$LASTEXITCODE")
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    foreach ($name in 'OSL_VALIDATION_SESSION', 'OSL_PROBE_EXIT', 'OSL_PROBE_DETAILED', 'OSL_PROBE_NO_LOG', 'OSL_PROBE_SLEEP_MS') { $info.EnvironmentVariables.Remove($name) }
    $info.EnvironmentVariables['OSL_PROGRESS'] = '0'
    $info.EnvironmentVariables['OSL_TEST_TOOL_BIN'] = $toolchain.Bin
    foreach ($key in $Environment.Keys) { $info.EnvironmentVariables[$key] = [string]$Environment[$key] }
    $process = [System.Diagnostics.Process]::Start($info)
    $out = $process.StandardOutput.ReadToEndAsync()
    $err = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(120000)) { Stop-TestProcessTree $process }
    return @{ Code = $process.ExitCode; Text = $out.Result + $err.Result }
}

try {
    $null = New-Item -ItemType Directory -Force -Path (Join-Path $tree 'tools'), (Join-Path $tree 'tests\support')
    foreach ($name in 'build.ps1', 'run.ps1', 'test.ps1', '_common.ps1', '_test_process.ps1', '_validation.ps1', '_linux_tests.ps1', '_game_run.ps1') {
        Copy-Item -LiteralPath (Join-Path $Root "tools\$name") -Destination (Join-Path $tree 'tools')
    }
    Copy-Item -LiteralPath (Join-Path $Root 'tests\support\test_temp_dir.ps1') -Destination (Join-Path $tree 'tests\support')
    [IO.File]::AppendAllText((Join-Path $tree 'tools\_common.ps1'), @'

function Resolve-Toolchain([string]$Requested) { return @{ Bin = $env:OSL_TEST_TOOL_BIN } }
function Sync-GpuDependencies { return @() }
function Sync-AngleRuntime([string]$ToolBin) { return 'angle' }
function Install-GameRuntime([string]$Exe, [string]$Runtime, [string]$ToolBin) { }
'@, $utf8)
    New-Manifest $debugDir $allTargets
    New-Manifest $releaseDir $allTargets
    [IO.File]::WriteAllText((Join-Path $debugDir 'CMakeCache.txt'), "CMAKE_BUILD_TYPE:STRING=RelWithDebInfo`n", $utf8)
    [IO.File]::WriteAllText((Join-Path $releaseDir 'CMakeCache.txt'), "CMAKE_BUILD_TYPE:STRING=Release`n", $utf8)

    $parameters = (Get-Command (Join-Path $Root 'tools\build.ps1')).Parameters.Keys
    foreach ($name in 'Release', 'Run', 'Clean', 'CheckImports', 'VerboseRuntime', 'Version', 'TimeoutSeconds', 'LoaderArgs', 'Verbose') {
        Check ($parameters -contains $name) "build.ps1 keeps -$name"
    }
    $parameters = (Get-Command (Join-Path $Root 'tools\test.ps1')).Parameters.Keys
    foreach ($name in 'Group', 'TimeoutSeconds', 'Verbose', 'Linux', 'Test', 'List', 'Jobs') { Check ($parameters -contains $name) "test.ps1 keeps -$name" }

    $r = Invoke-Tool 'build.ps1'
    $first = Join-Path $runs 'run_001'
    Check ($r.Code -eq 0 -and $r.Text -like "*Build (RelWithDebInfo) - logs: $first*" -and $r.Text -like '*VALIDATION PASSED*' -and $r.Text -like '*Build: PASS*') 'a build prints its configuration, run folder and result' $r
    Check ($r.Text -like "*Summary: $first\summary.txt*" -and $r.Text -like "*Full log: $first\validation.log*") 'and the full paths of its reports' $r
    foreach ($name in 'summary.txt', 'summary.json', 'validation.log', 'build.log', 'suites\build-game.log') {
        Check (Test-Path -LiteralPath (Join-Path $first $name)) "run_001 holds $name"
    }
    Check (@(Get-Logs).Count -eq 0) 'a plain build starts nothing'
    $firstSummary = Read-Text (Join-Path $first 'summary.txt')

    $r = Invoke-Tool 'build.ps1' '-Run'
    $log = Get-Log 1
    Check ($r.Code -eq 0 -and $r.Text -like "*Runtime log: $log*" -and $r.Text -like '*VALIDATION PASSED*') 'a run prints the exact runtime log path' $r
    Check ((Read-Text $log) -like '*`[probe`] argument --keep-log*') 'the run log holds the run'
    Check ($r.Text -notlike '*`[run`] log*' -and $r.Text -like '*-VerboseRuntime streams it here*') 'the terminal stays concise' $r
    Check ((@(Get-Runs) -join ',') -eq 'run_001,run_002' -and (Read-Text (Join-Path $first 'summary.txt')) -eq $firstSummary) 'each run gets its own folder and earlier ones stay'
    Check ((Read-Text (Join-Path $runs 'latest\summary.txt')) -eq (Read-Text (Join-Path $runs 'run_002\summary.txt'))) 'latest follows the newest run'
    $firstLog = Read-Text $log

    $r = Invoke-Tool 'build.ps1' '-Run' @{ OSL_PROBE_DETAILED = '0' }
    Check ($r.Code -eq 0 -and (Test-Path -LiteralPath (Get-Log 2)) -and $r.Text -like "*Runtime log: $(Get-Log 2)*") 'the log stays with Detailed logging off' $r
    Check ((Read-Text $log) -eq $firstLog) 'the earlier log is untouched'

    $r = Invoke-Tool 'build.ps1' '-Run' @{ OSL_PROBE_EXIT = '7' }
    Check ($r.Code -eq 7 -and $r.Text -like '*exit code 7*' -and $r.Text -like "*Runtime log: $(Get-Log 3)*" -and $r.Text -like '*Abnormal exit*`[probe`] argument --keep-log*') 'a failed run returns its code with the log path and last lines' $r

    $r = Invoke-Tool 'build.ps1' '-Run' @{ OSL_PROBE_EXIT = '30' }
    Check ($r.Code -eq 30 -and $r.Text -like '*sceSystemServiceLoadExec*' -and $r.Text -notlike '*Abnormal exit*') 'LoadExec is not reported as abnormal' $r

    $count = @(Get-Logs).Count
    $r = Invoke-Tool 'build.ps1' '-Run' @{ OSL_PROBE_EXIT = '1'; OSL_PROBE_NO_LOG = '1' }
    Check ($r.Code -eq 1 -and $r.Text -like '*This run wrote no runtime log*' -and $r.Text -notlike '*Runtime log: *' -and @(Get-Logs).Count -eq $count) 'a run without a log says so instead of naming an earlier one' $r

    $other = Join-Path $work.Path 'other logs'
    $r = Invoke-Tool 'build.ps1' "-Run -VerboseRuntime -LoaderArgs '--logs','$other','--launcher'"
    $log = Join-Path $other 'odin_sphere_leifthrasir_001.log'
    Check ($r.Code -eq 0 -and $r.Text -like '*`[run`] log*' -and $r.Text -like "*Runtime log: $log*") '-VerboseRuntime streams the output and --logs moves the log' $r
    Check ((Read-Text $log) -like '*`[probe`] argument --launcher*') 'loader arguments pass through'

    $file = Join-Path $work.Path 'single.log'
    $r = Invoke-Tool 'build.ps1' "-Run -LoaderArgs '--log','$file'"
    Check ($r.Code -eq 0 -and $r.Text -like "*Runtime log: $file*") '--log names the run log' $r

    $r = Invoke-Tool 'build.ps1' '-Run -TimeoutSeconds 3' @{ OSL_PROBE_SLEEP_MS = '60000' }
    $log = @(Get-Logs)[-1]
    Check ($r.Text -like '*Stopping odin_sphere_leifthrasir.exe after 3 seconds*' -and $r.Text -like "*Runtime log: $(Join-Path $logs $log)*") '-TimeoutSeconds stops the program and names its log' $r
    Check ((Read-Text (Join-Path $logs $log)) -like '*`[probe`] argument --osl-skip-launcher*') '-TimeoutSeconds skips the launcher'

    $r = Invoke-Tool 'build.ps1' '-Run -CheckImports'
    Check ($r.Code -eq 0 -and $r.Text -like '*`[probe`] argument --check-imports*') '-CheckImports keeps its output live' $r

    $r = Invoke-Tool 'build.ps1' '-Release -Run'
    Check ($r.Code -eq 0 -and $r.Text -like '*Build (Release) - logs:*' -and $r.Text -like "*Built $releaseDir\bin\odin_sphere_leifthrasir.exe*") '-Release builds and runs its own folder' $r

    $r = Invoke-Tool 'run.ps1' '' @{ OSL_PROBE_EXIT = '5' }
    Check ($r.Code -eq 5 -and $r.Text -like '*Runtime log: *') 'run.ps1 returns the program''s exit code' $r

    $count = @(Get-Runs).Count
    $r = Invoke-Tool 'build.ps1' '' @{ OSL_VALIDATION_SESSION = '1' }
    Check ($r.Code -eq 0 -and $r.Text -notlike '*VALIDATION*' -and @(Get-Runs).Count -eq $count) 'inside another validation run build.ps1 opens none of its own' $r

    $previous = @(Get-Runs)
    $r = Invoke-Tool 'test.ps1' '-Group Updater'
    $next = Join-Path $runs ('run_{0:D3}' -f ($previous.Count + 1))
    Check ($r.Code -eq 0 -and $r.Text -like "*Tests (RelWithDebInfo) - logs: $next*" -and $r.Text -like '*VALIDATION PASSED*') 'test.ps1 continues the numbering of build.ps1' $r
    Check ($r.Text -like '*Test suites: 4*' -and $r.Text -like '*Passed: 3 | Failed: 0*Skipped: 1*' -and $r.Text -like '*Updater*PARTIAL*') 'every step of the group is counted, the missing release helper as skipped' $r
    Check ($r.Text -like "*Summary: $next\summary.txt*" -and $r.Text -like "*Full log: $next\validation.log*" -and (Test-Path -LiteralPath (Join-Path $next 'tests.log'))) 'with its reports' $r
    Check ((@(Get-Runs).Count -eq $previous.Count + 1) -and (Read-Text (Join-Path $first 'summary.txt')) -eq $firstSummary) 'earlier runs stay'

    $r = Invoke-Tool 'test.ps1' '-Group Updater' @{ OSL_PROBE_EXIT = '3' }
    Check ($r.Code -eq 1 -and $r.Text -like '*VALIDATION FAILED*' -and $r.Text -like '*Passed: 0 | Failed: 3*' -and $r.Text -like '*exit code 3*') 'failing tests fail the run and all of them run' $r

    $count = @(Get-Runs).Count
    $r = Invoke-Tool 'test.ps1' '-Group Updater -List'
    Check ($r.Code -eq 0 -and $r.Text -like '*osl-update-tests*Windows, Linux*' -and $r.Text -like '*osl-update-helper-tests*Windows only*' -and $r.Text -notlike '*osl-savedata-tests*' -and @(Get-Runs).Count -eq $count) '-List names the steps and their platforms and runs nothing' $r

    $r = Invoke-Tool 'test.ps1' '-Group Updater -Test osl-update-net*'
    Check ($r.Code -eq 0 -and $r.Text -like '*Test suites: 1*' -and $r.Text -like '*Tests: osl-update-net**' -and $r.Text -like '*Passed: 1 | Failed: 0*') '-Test runs only the matching steps' $r

    $count = @(Get-Runs).Count
    foreach ($arguments in '-Test nothing*', '-Jobs 9', '-Linux -Group Updater -Test osl-update-helper-tests') {
        $r = Invoke-Tool 'test.ps1' $arguments
        Check ($r.Code -ne 0 -and $r.Text -notlike '*VALIDATION PASSED*' -and @(Get-Runs).Count -eq $count) "test.ps1 $arguments is refused before anything runs" $r
    }

    $r = Invoke-Tool 'test.ps1' '-Group Updater -Jobs 3'
    Check ($r.Code -eq 0 -and $r.Text -like '*Passed: 3 | Failed: 0*Skipped: 1*' -and $r.Text -like '*Updater*PARTIAL*') '-Jobs runs side by side with the same counts' $r
    $r = Invoke-Tool 'test.ps1' '-Group Updater -Jobs 3' @{ OSL_PROBE_EXIT = '3' }
    Check ($r.Code -eq 1 -and $r.Text -like '*Passed: 0 | Failed: 3*') 'and keeps every failure' $r

    New-Manifest $debugDir $allTargets @('osl-update-network-tests')
    Remove-Item -LiteralPath (Join-Path $debugDir 'bin\osl-update-network-tests.exe')
    $r = Invoke-Tool 'test.ps1' '-Group Updater'
    Check ($r.Code -eq 1 -and $r.Text -like '*Build: FAIL*' -and $r.Text -like '*Blocked: 1*' -and $r.Text -like '*Passed: 2 |*' -and $r.Text -like '*simulated compile failure*') 'a test that did not build is blocked and the others run' $r

    $count = @(Get-Runs).Count
    $r = Invoke-Tool 'test.ps1' '-Group Nothing'
    Check ($r.Code -eq 1 -and $r.Text -like '*Unknown group*' -and @(Get-Runs).Count -eq $count) 'an unknown group is refused before anything runs' $r

    New-Manifest $debugDir $allTargets @('odin_sphere_leifthrasir')
    Remove-Item -LiteralPath (Join-Path $debugDir 'bin\odin_sphere_leifthrasir.exe')
    $count = @(Get-Logs).Count
    $r = Invoke-Tool 'build.ps1' '-Run'
    Check ($r.Code -eq 1 -and $r.Text -like '*VALIDATION FAILED*' -and $r.Text -like '*Build: FAIL*' -and $r.Text -like '*main.cpp:3:1: error: simulated compile failure*') 'a failed build is reported with its error' $r
    Check ($r.Text -notlike '*Starting odin_sphere_leifthrasir.exe*' -and @(Get-Logs).Count -eq $count) 'and nothing is started' $r

    Remove-Item -LiteralPath (Join-Path $debugDir 'build.ninja')
    $r = Invoke-Tool 'test.ps1' '-Group Updater'
    Check ($r.Code -eq 1 -and $r.Text -like '*Run tools\build.ps1 once first*') 'test.ps1 asks for a configured build' $r
}
finally {
    Remove-TestTempDirectory $work
}

"build script tests: $checks checks, $failures failures"
if ($failures) { exit 1 }
