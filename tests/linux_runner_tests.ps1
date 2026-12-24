<#
.SYNOPSIS
  Checks tools\test.ps1 -Linux: by default with a stand-in runner that prints the markers, with -Wsl the real
  tools\_test_linux.sh in UbuntuBuild on synthetic steps and a throwaway ninja tree (nothing of the project is built).
  -Wsl ends with exit code 77 (not run) where the distribution is missing.
#>
param([switch]$Wsl)

$ErrorActionPreference = 'Stop'
$Root = Split-Path $PSScriptRoot -Parent
. (Join-Path $Root 'tools\_common.ps1')
. (Join-Path $Root 'tools\_test_process.ps1')
. (Join-Path $Root 'tools\_validation.ps1')
. (Join-Path $Root 'tools\_linux_tests.ps1')

if ($Wsl) {
    $target = Get-LinuxTarget
    if ($target.Problem) { "not run: $($target.Problem)"; exit 77 }
}

$checks = 0
$failures = 0
function Check([bool]$Condition, [string]$Text, $Run = $null) {
    $script:checks++
    if ($Condition) { return }
    $script:failures++
    Write-Host "FAIL $Text"
    if ($Run) { Write-Host "  exit $($Run.Code)"; Write-Host $Run.Text; Write-Host $Run.Summary }
}

$work = New-TestTempDirectory 'osl-linux-runner-tests' $Root
$PowerShell = (Get-Process -Id $PID).Path
$utf8 = New-Object Text.UTF8Encoding($false)
$accented = 'sp ' + [char]0xE9 + ' ' + [char]0x65E5

function Quote([string]$Text) { return "'" + ($Text -replace "'", "''") + "'" }

$prelude = @"
`$ErrorActionPreference = 'Stop'
foreach (`$name in '_common', '_test_process', '_validation', '_linux_tests') { . (Join-Path $(Quote $Root) "tools\`$name.ps1") }
`$pwsh = $(Quote $PowerShell)
`$work = $(Quote $work.Path)
`$logs = Join-Path `$work 'logs'
function Plan([string]`$name, [int]`$seconds = 60, `$judge = `$null) { @{ Name = `$name; Target = ''; Seconds = `$seconds; Command = @(`$name); Directory = '/'; Judge = `$judge } }
function Fake([string]`$script, `$steps, [string[]]`$build = @()) {
    Invoke-LinuxRunner `$pwsh @('-NoProfile', '-NonInteractive', '-Command', `$script) `$steps `$build
}
"@

function Invoke-Scenario([string]$Name, [string]$Body) {
    $script = Join-Path $work.Path "$Name.ps1"
    [IO.File]::WriteAllText($script, "$prelude`r`n$Body", (New-Object Text.UTF8Encoding($true)))
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $PowerShell
    $info.Arguments = ConvertTo-TestArgumentString @('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', $script)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = $utf8
    $info.EnvironmentVariables['OSL_PROGRESS'] = '0'
    $process = [System.Diagnostics.Process]::Start($info)
    $out = $process.StandardOutput.ReadToEndAsync()
    $err = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit(240000)) { Stop-TestProcessTree $process }
    $text = $out.Result + $err.Result
    $directory = if ($text -match 'logs: (.+?run_\d+)') { $Matches[1] } else { '' }
    $read = { param($file) if ($directory -and (Test-Path -LiteralPath (Join-Path $directory $file))) { [IO.File]::ReadAllText((Join-Path $directory $file)) } else { '' } }.GetNewClosure()
    return @{ Code = $process.ExitCode; Text = $text; Read = $read; Summary = (& $read 'summary.txt') }
}

function Test-Protocol {
    $r = Invoke-Scenario 'results' @'
Start-Validation 'Linux tests' @('Build', 'Standard tests') 9 $false $logs -Header 'Platform: fake'
$judge = { param($log) if (-not (Select-String -LiteralPath $log -Pattern 'checks, 0 failures' -Quiet)) { return 'expected output not found' } }
$steps = @((Plan 'good'), (Plan 'bad'), (Plan 'crash'), (Plan 'slow' 2), (Plan 'absent'), (Plan 'silent' 60 $judge), (Plan 'held'))
$null = Fake @"
 'ub-run says hello'
 '@@B|linux-environment'; '@@E|linux-environment|0|100'
 '@@B|build-tests'; '@@O|build-tests|[1/2] compiling'; '@@E|build-tests|0|100'
 '@@B|good'; '@@B|bad'; '@@O|good|fine | with a bar'; '@@O|bad|FAIL line 7: broke'; '@@E|good|0|1500'; '@@E|bad|1|10'
 '@@B|crash'; '@@E|crash|139|10'
 '@@B|slow'; '@@E|slow|124|2000'
 '@@B|absent'; '@@E|absent|77|10'
 '@@B|silent'; '@@E|silent|0|10'
 '@@S|held|blocked|held did not build'
 '@@DONE'
"@ $steps @('linux-environment', 'build-tests')
exit (Complete-Validation)
'@
    Check ($r.Code -eq 1 -and $r.Summary -like '*VALIDATION FAILED*' -and $r.Summary -like '*Platform: fake*' -and $r.Summary -like '*Build: PASS*') 'a Linux failure fails the run' $r
    Check ($r.Summary -like '*Test suites: 7*' -and $r.Summary -like '*Passed: 1 | Failed: 2 | Crashed: 1 | Timed out: 1 | Blocked: 1 | Not run: 1 | Skipped: 0*') 'every outcome is counted apart' $r
    Check ($r.Summary -like '*FAIL line 7: broke*' -and $r.Summary -like '*exit code 139 (signal 11)*' -and $r.Summary -like '*silent  (FAILED*expected output not found*') 'failures carry their lines, signal and missing output' $r
    Check ((& $r.Read 'suites\good.log') -like '*fine | with a bar*' -and (& $r.Read 'suites\bad.log') -notlike '*fine*' -and (& $r.Read 'build.log') -like '*compiling*') 'each suite has its own log' $r
    Check ((& $r.Read 'suites\linux-environment.log') -like '*ub-run says hello*') 'output before the first marker belongs to the environment' $r

    $r = Invoke-Scenario 'lost' @'
Start-Validation 'Linux tests' @('Standard tests') 3 $false $logs
$null = Fake "'@@B|one'; '@@E|one|0|1'; '@@B|two'; '@@O|two|half way'; exit 5" @((Plan 'one'), (Plan 'two'), (Plan 'three'))
exit (Complete-Validation)
'@
    Check ($r.Code -eq 1 -and $r.Summary -like '*Passed: 1 | Failed: 1 |*Blocked: 1*' -and $r.Summary -like '*the Linux runner ended before this finished*exit code 5*') 'a runner that dies never passes what it did not finish' $r
    Check ((& $r.Read 'suites\two.log') -like '*half way*') 'and keeps the partial log' $r

    $r = Invoke-Scenario 'unreported' @'
Start-Validation 'Linux tests' @('Standard tests') 2 $false $logs
$null = Fake "'@@B|one'; '@@E|one|0|1'; '@@DONE'" @((Plan 'one'), (Plan 'forgotten'))
exit (Complete-Validation)
'@
    Check ($r.Code -eq 1 -and $r.Summary -like '*Blocked: 1*' -and $r.Summary -like '*forgotten: the Linux runner never reported it*') 'a step never reported is blocked' $r

    $r = Invoke-Scenario 'missing' @'
Start-Validation 'Linux tests' @('Build', 'Standard tests') 3 $false $logs
$null = Invoke-LinuxRunner 'no-such-wsl.exe' @() @((Plan 'one')) @('linux-environment', 'build-tests')
exit (Complete-Validation)
'@
    Check ($r.Code -eq 1 -and $r.Summary -like '*Build: FAIL*' -and $r.Summary -like '*program was not found*' -and $r.Summary -like '*Passed: 0 |*') 'a missing runner blocks everything' $r

    $r = Invoke-Scenario 'hung' @'
$script:LinuxEndGraceSeconds = 1
Start-Validation 'Linux tests' @('Standard tests') 2 $false $logs
$null = Fake "'@@B|stuck'; Start-Sleep 60" @((Plan 'stuck' 2), (Plan 'after'))
exit (Complete-Validation)
'@
    Check ($r.Code -eq 1 -and $r.Summary -like '*Timed out: 1*' -and $r.Summary -like '*Blocked: 1*' -and $r.Summary -like '*stuck did not end in time*') 'a runner that hangs is stopped' $r

    $r = Invoke-Scenario 'interrupted' @'
function Wait-TestOutput { if ($script:Validation.Open.Count) { throw 'stopped by the user' }; Start-Sleep -Milliseconds 50 }
Start-Validation 'Linux tests' @('Standard tests') 2 $false $logs
try { $null = Fake "'@@B|running'; Start-Sleep 60" @((Plan 'running'), (Plan 'later')) }
finally { if (-not $script:Validation.Closed) { $null = Complete-Validation -Interrupted } }
'@
    Check ($r.Code -ne 0 -and $r.Summary -like '*VALIDATION INTERRUPTED*' -and $r.Summary -like '*running  (INTERRUPTED*' -and $r.Summary -notlike '*VALIDATION PASSED*') 'an interrupted run is recorded' $r

    $plan = Join-Path $work.Path 'plan.tsv'
    Write-LinuxPlan $plan @{ OSL_SAVE_CORPUS = "/mnt/c/$accented" } @(
        @{ Name = 'exe'; Target = 'osl-x'; Seconds = 9; Directory = "/mnt/c/$accented"; Command = @('/b/osl-x', '--flag') },
        @{ Name = 'script'; Target = ''; Seconds = 9; Directory = '/r'; Command = @('bash', 'a b.sh') })
    $text = [IO.File]::ReadAllText($plan, $utf8)
    Check ($text -notmatch "`r" -and $text.Contains("env`tOSL_SAVE_CORPUS`t/mnt/c/$accented`n") -and
        $text.Contains("step`texe`tosl-x`t9`t/mnt/c/$accented`t/b/osl-x`t--flag`n") -and $text.Contains("step`tscript`t-`t9`t/r`tbash`ta b.sh`n")) 'the plan keeps spaces and Unicode, with LF lines'
    Check ((Get-LinuxStepResult 137 9 9).Status -eq 'timeout' -and (Get-LinuxStepResult 137 1 9).Status -eq 'crashed' -and
        (Get-LinuxStepResult 127 1 9).Status -eq 'failed' -and (Get-LinuxStepResult 2 1 9).Status -eq 'failed') 'exit codes are classified'
}

function Invoke-RealRunner([string]$Name, [string]$Body) {
    $real = @"
`$distro = $(Quote $target.Distro)
`$runner = ConvertTo-LinuxPath `$distro (Join-Path $(Quote $Root) 'tools\_test_linux.sh')
`$here = ConvertTo-LinuxPath `$distro `$work
function Sh([string]`$name, [string]`$script, [int]`$seconds = 60, [string]`$target = '') {
    @{ Name = `$name; Target = `$target; Seconds = `$seconds; Command = @('bash', '-c', `$script); Directory = `$here; Judge = `$null }
}
function Real(`$steps, [string]`$script = `$runner, [hashtable]`$environment = @{}, [string[]]`$build = @(), [int]`$jobs = 1) {
    `$plan = Join-Path `$script:Validation.Directory 'linux-plan.tsv'
    Write-LinuxPlan `$plan `$environment `$steps
    Invoke-LinuxRunner 'wsl.exe' @('-d', `$distro, '--exec', 'bash', `$script, (ConvertTo-LinuxPath `$distro `$plan), "`$jobs") `$steps `$build `$distro
}
"@
    return Invoke-Scenario $Name "$real`r`n$Body"
}

function Test-RealRunner {
    $null = New-Item -ItemType Directory -Force -Path (Join-Path $work.Path $accented)
    $r = Invoke-RealRunner 'real' @"
`$logs = Join-Path `$work $(Quote "$accented\logs")
Start-Validation 'Linux tests' @('Standard tests') 7 `$false `$logs
`$null = Real @(
    (Sh 'pass' 'echo "$accented"; echo to-stderr >&2; printf no-newline'),
    (Sh 'fail' 'echo "FAIL real"; exit 3'),
    (Sh 'crash' 'kill -SEGV `$`$'),
    (Sh 'slow' 'echo started; sleep 30' 2),
    (Sh 'absent' 'exit 77'),
    (Sh 'env' 'echo "corpus=`$OSL_SAVE_CORPUS tmp=`$TMPDIR"'),
    @{ Name = 'noprogram'; Target = ''; Seconds = 9; Command = @('no-such-program'); Directory = `$here; Judge = `$null }
) -environment @{ OSL_SAVE_CORPUS = (ConvertTo-LinuxPathList `$distro (`$work + ';' + (Join-Path `$work $(Quote $accented)))) }
exit (Complete-Validation)
"@
    Check ($r.Code -eq 1 -and $r.Summary -like '*Passed: 2 | Failed: 2 | Crashed: 1 | Timed out: 1 | Blocked: 0 | Not run: 1*') 'the real runner classifies each step' $r
    $log = & $r.Read 'suites\pass.log'
    Check ($log -like "*$accented*" -and $log -like '*to-stderr*' -and $log -like '*no-newline*') 'stdout, stderr, Unicode and an unfinished line are captured' $r
    Check ((& $r.Read 'suites\env.log') -match 'corpus=/mnt/\S+;/mnt/.+ tmp=/\S+') 'paths are converted and each step has a temporary folder' $r
    Check ((& $r.Read 'suites\slow.log') -like '*started*') 'a timed out step keeps its output' $r

    $r = Invoke-RealRunner 'parallel' @'
Start-Validation 'Linux tests' @('Standard tests') 2 $false $logs
$null = Real @((Sh 'first' 'for i in $(seq 100); do [ -e second-started ] && exit 0; sleep 0.1; done; exit 1'), (Sh 'second' 'touch second-started')) -jobs 2
exit (Complete-Validation)
'@
    Check ($r.Code -eq 0 -and $r.Summary -like '*Passed: 2 | Failed: 0*') 'two jobs run side by side' $r

    $tree = Join-Path $work.Path 'tree'
    $build = Join-Path $tree 'build\cmake\linux'
    $null = New-Item -ItemType Directory -Force -Path $build, (Join-Path $tree 'tools'), (Join-Path $build 'bin')
    Copy-Item -LiteralPath (Join-Path $Root 'tools\_test_linux.sh') -Destination (Join-Path $tree 'tools')
    [IO.File]::WriteAllText((Join-Path $tree 'tools\build.sh'), "[ ! -e `"`$(dirname `"`$0`")/broken`" ] || { echo 'ERROR: missing tool' >&2; exit 1; }`n", $utf8)
    [IO.File]::WriteAllText((Join-Path $build 'build.ninja'), "rule make`n  command = touch `$out`nrule broken`n  command = echo 'main.cpp:3:1: error: simulated compile failure'; false`nbuild good: make`nbuild bad: broken`n", $utf8)
    # UB_RUN_ID keeps the throwaway tree out of ub-run and its locks.
    $body = @'
Start-Validation 'Linux tests' @('Build', 'Standard tests') 4 $false $logs
$tree = "$here/tree/tools/_test_linux.sh"
$null = Real @((Sh 'good-test' 'echo ran' 60 'good'), (Sh 'bad-test' 'echo old-program' 60 'bad')) $tree @{ UB_RUN_ID = 'infrastructure-test' } @('linux-environment', 'build-tests')
exit (Complete-Validation)
'@
    $r = Invoke-RealRunner 'compile' $body
    Check ($r.Code -eq 1 -and $r.Summary -like '*Build: FAIL*' -and $r.Summary -like '*main.cpp:3:1: error: simulated compile failure*' -and
        $r.Summary -like '*Passed: 1 |*Blocked: 1*' -and $r.Summary -like '*bad-test: bad did not build*') 'a compile failure blocks only its own test' $r

    [IO.File]::WriteAllText((Join-Path $tree 'tools\broken'), '', $utf8)
    $r = Invoke-RealRunner 'environment' $body
    Check ($r.Code -eq 1 -and $r.Summary -like '*ERROR: missing tool*' -and $r.Summary -like '*Passed: 0 |*Blocked: 2*') 'a missing dependency blocks every test' $r

    $r = Invoke-RealRunner 'stopped' @'
function Wait-TestOutput($Jobs) { Start-Sleep -Milliseconds 100; if (@($script:Validation.Open | Where-Object { [IO.File]::ReadAllText($_.Log) -like '*sleeping*' }).Count) { throw 'stopped by the user' } }
Start-Validation 'Linux tests' @('Standard tests') 1 $false $logs
try { $null = Real @((Sh 'running' 'echo sleeping; sleep 47.25')) }
finally {
    if (-not $script:Validation.Closed) { $null = Complete-Validation -Interrupted }
    Start-Sleep 3
    "left=$((Invoke-Wsl @('-d', $distro, '--exec', 'pgrep', '-fc', 'sleep 47[.]25')).Lines -join '')"
}
'@
    Check ($r.Summary -like '*VALIDATION INTERRUPTED*' -and $r.Text -like '*left=0*') 'stopping the run ends its Linux processes' $r
}

try {
    if ($Wsl) { Test-RealRunner } else { Test-Protocol }
} finally {
    Remove-TestTempDirectory $work
}

"linux runner tests: $checks checks, $failures failures"
if ($failures) { exit 1 }
