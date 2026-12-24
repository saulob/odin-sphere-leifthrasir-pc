# The validation run of tools\build.ps1 and tools\test.ps1: one numbered folder under build\logs\validation, every
# process writing its own log as it runs, one progress area in the terminal, and summary.txt and summary.json (copied to
# latest\). Dot-sourced after _common.ps1 and _test_process.ps1. Starts no game or window.

$script:ValidationStageLogs = @{ 'Build' = 'build.log'; 'Standard tests' = 'tests.log' }
$script:ValidationBadStates = 'failed', 'crashed', 'timeout', 'blocked'
$script:ValidationBuildSeconds = 5400
$script:Validation = $null
$script:ValidationStale = @()

function Open-ValidationLog([string]$Path) {
    $stream = New-Object IO.FileStream($Path, [IO.FileMode]::Append, [IO.FileAccess]::Write, [IO.FileShare]::ReadWrite)
    $writer = New-Object IO.StreamWriter($stream, (New-Object Text.UTF8Encoding($false)))
    $writer.AutoFlush = $true
    return $writer
}

function New-ValidationRunDirectory([string]$Root) {
    $null = New-Item -ItemType Directory -Force -Path $Root
    $last = Get-ChildItem -LiteralPath $Root -Directory -Filter 'run_*' | ForEach-Object {
        if ($_.Name -match '^run_(\d{3,})$') { [int]$Matches[1] }
    } | Measure-Object -Maximum
    $dir = Join-Path $Root ('run_{0:D3}' -f ([int]$last.Maximum + 1))
    $null = New-Item -ItemType Directory -Path $dir
    return $dir
}

function Test-ProgressTerminal {
    switch ($env:OSL_PROGRESS) { '1' { return $true } '0' { return $false } }
    try { return -not [Console]::IsOutputRedirected -and [bool]$Host.UI.SupportsVirtualTerminal } catch { return $false }
}

function Start-Validation([string]$Title, [string[]]$Stages, [int]$Total, [bool]$ShowVerbose = $false,
                          [string]$Root = (Join-Path $script:RepoRoot 'build\logs\validation'), [string[]]$Header = @()) {
    $directory = New-ValidationRunDirectory $Root
    $latest = Join-Path $Root 'latest'
    $null = New-Item -ItemType Directory -Force -Path (Join-Path $directory 'suites'), $latest
    $encoding = [Console]::OutputEncoding
    try { [Console]::OutputEncoding = New-Object Text.UTF8Encoding($false) } catch { $null = $_ }
    $script:ValidationStale = @()
    $script:Validation = @{
        Title = $Title; Stages = $Stages; Total = $Total; Directory = $directory; Latest = $latest
        Clock = [System.Diagnostics.Stopwatch]::StartNew(); Results = New-Object System.Collections.Generic.List[object]
        Live = New-Object System.Collections.Generic.List[object]; Current = $null; Logs = @{}; Stage = ''
        Extra = New-Object System.Collections.Generic.List[string]; Verbose = $ShowVerbose; Header = $Header
        Open = New-Object System.Collections.Generic.List[object]
        Interactive = -not $ShowVerbose -and (Test-ProgressTerminal); Drawn = 0; LastDraw = 0.0; Closed = $false; Encoding = $encoding
        Log = Open-ValidationLog (Join-Path $directory 'validation.log')
    }
    $script:Validation.Log.WriteLine("$Title, started $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz')")
    foreach ($line in $Header) { $script:Validation.Log.WriteLine($line) }
    [Console]::WriteLine("$Title - logs: $directory")
    Write-ValidationFiles 'RUNNING'
}

function Get-ValidationStageLog([string]$Stage) {
    $v = $script:Validation
    if (-not $v.Logs.ContainsKey($Stage)) { $v.Logs[$Stage] = Open-ValidationLog (Join-Path $v.Directory $script:ValidationStageLogs[$Stage]) }
    return $v.Logs[$Stage]
}

function Add-ValidationStageLine([string]$Stage, [string]$Entry) {
    $v = $script:Validation
    $v.Log.WriteLine($Entry)
    (Get-ValidationStageLog $Stage).WriteLine($Entry)
    if ($v.Verbose) { [Console]::WriteLine($Entry) }
}

function Add-ValidationLine($Step, [string]$Line) {
    $Line = $Line -replace "$([char]27)\[[0-9;?]*[A-Za-z]", ''
    if ($Step.Writer) { $Step.Writer.WriteLine($Line) }
    Add-ValidationStageLine $Step.Stage "[$($Step.Name)] $Line"
}

function New-ValidationStep([string]$Name, [string]$Stage) {
    $v = $script:Validation
    if ($v.Stage -ne $Stage) {
        $v.Stage = $Stage
        if (-not $v.Interactive) { [Console]::WriteLine("== $Stage") }
    }
    if (-not $v.Interactive) { $v.LastDraw = $v.Clock.Elapsed.TotalSeconds }
    $log = Join-Path $v.Directory ('suites\' + ($Name -replace '[^\w.-]', '_') + '.log')
    return [pscustomobject]@{ Name = $Name; Stage = $Stage; Status = 'running'; Code = $null; Seconds = 0.0; Detail = ''
                              Log = $log; Writer = (Open-ValidationLog $log); Failures = @(); Judge = $null; Clock = [System.Diagnostics.Stopwatch]::StartNew() }
}

function Complete-ValidationStep($Step, [string]$Status, [string]$Detail = '', $Code = $null, $Seconds = $null) {
    $v = $script:Validation
    if ($Step.Writer) { $Step.Writer.Dispose(); $Step.Writer = $null }
    $Step.Status = $Status
    $Step.Detail = $Detail
    $Step.Code = $Code
    $Step.Seconds = if ($null -ne $Seconds) { $Seconds } else { [Math]::Round($Step.Clock.Elapsed.TotalSeconds, 1) }
    if ($Status -in 'failed', 'crashed', 'timeout', 'interrupted') { $Step.Failures = @(Get-ValidationFailures $Step.Log) }
    $v.Results.Add($Step)
    $null = $v.Open.Remove($Step)
    $exit = if ($null -ne $Code) { "(exit $Code)" } else { '' }
    $v.Log.WriteLine("[$($Step.Name)] $($Status.ToUpperInvariant()) after $($Step.Seconds) s $exit $Detail")
    if (-not $v.Interactive) {
        $note = if ($Status -eq 'passed') { '' } else { " - $Detail" }
        [Console]::WriteLine(('[{0}/{1}] {2,-7} {3} ({4} s){5}' -f $v.Results.Count, $v.Total, $Status.ToUpperInvariant(), $Step.Name, $Step.Seconds, $note))
    }
    Write-ValidationFiles 'RUNNING'
    Write-ValidationProgress -Force
}

# A step that did not execute: blocked (a prerequisite failed), not run (a prerequisite is missing) or skipped (optional).
function Add-ValidationSkip([string]$Name, [string]$Stage, [string]$Status, [string]$Detail) {
    $step = New-ValidationStep $Name $Stage
    Add-ValidationLine $step "$($Status.ToUpperInvariant()): $Detail"
    Complete-ValidationStep $step $Status $Detail $null 0
}

function Start-ValidationStep([string]$Name, [string]$Stage, [string]$File, [string[]]$Arguments = @(),
                              [int]$Seconds = $script:DefaultTestSeconds, [hashtable]$Options = @{}) {
    $step = New-ValidationStep $Name $Stage
    Add-ValidationLine $step "> $File $($Arguments -join ' ')"
    $environment = @{ NO_COLOR = '1' }
    if ($Options.ContainsKey('Environment')) { foreach ($key in $Options.Environment.Keys) { $environment[$key] = $Options.Environment[$key] } }
    $directory = if ($Options.ContainsKey('Directory')) { $Options.Directory } else { '' }
    $job = Start-TestProcess $Name $File $Arguments $Seconds $directory $environment -SharedTemporary:([bool]$Options['SharedTemporary'])
    $job.Tag = $step
    if ($Options.ContainsKey('Judge')) { $step.Judge = $Options.Judge }
    $job.OnLine = { param($line, $job) Add-ValidationLine $job.Tag $line }
    $script:Validation.Live.Add($job)
    Write-ValidationProgress -Force
    return $job
}

# Reads every running program while waiting for this one, so a background run never stalls on a full pipe.
function Wait-ValidationStep($Job) {
    $v = $script:Validation
    while ($true) {
        $running = $false
        foreach ($live in $v.Live.ToArray()) {
            $alive = Read-TestProcess $live
            if ([object]::ReferenceEquals($live, $Job)) { $running = $alive }
        }
        if (-not $running) { break }
        Wait-TestOutput $v.Live
        Write-ValidationProgress
    }
    $result = Complete-TestProcess $Job
    $null = $v.Live.Remove($Job)
    $status = if ($result.Status -eq 'failed' -and $result.Code -eq 77) { 'not run' } else { $result.Status }
    if ($status -eq 'not started') { $status = 'failed' }
    $code = if ($result.Status -in 'timeout', 'not started') { $null } else { $result.Code }
    $detail = $result.Detail
    Complete-JudgedStep $Job.Tag $status $detail $code $result.Seconds
    return $Job.Tag
}

# The judge reads the closed log: an exit code of 0 is not enough when expected output is missing.
function Complete-JudgedStep($Step, [string]$Status, [string]$Detail, $Code, $Seconds) {
    if ($Step.Judge -and $Status -eq 'passed') {
        $Step.Writer.Dispose()
        $Step.Writer = $null
        $reason = [string](& $Step.Judge $Step.Log)
        if ($reason) {
            $Status = 'failed'
            $Detail = $reason
            [IO.File]::AppendAllText($Step.Log, "FAIL $reason`r`n")
            Add-ValidationStageLine $Step.Stage "[$($Step.Name)] FAIL $reason"
        }
    }
    Complete-ValidationStep $Step $Status $Detail $Code $Seconds
}

# Returns the first of these jobs to end, reading every running one meanwhile.
function Wait-ValidationAny($Jobs) {
    $v = $script:Validation
    while ($true) {
        $ended = $null
        foreach ($live in $v.Live.ToArray()) {
            $alive = Read-TestProcess $live
            if (-not $alive -and -not $ended -and $Jobs -contains $live) { $ended = $live }
        }
        if ($ended) { return $ended }
        Wait-TestOutput $v.Live
        Write-ValidationProgress
    }
}

function Invoke-ValidationStep([string]$Name, [string]$Stage, [string]$File, [string[]]$Arguments = @(),
                               [int]$Seconds = $script:DefaultTestSeconds, [hashtable]$Options = @{}) {
    return Wait-ValidationStep (Start-ValidationStep $Name $Stage $File $Arguments $Seconds $Options)
}

# An in-process step (preparation, configuration): everything it prints goes to its log, and a throw fails it.
function Invoke-ValidationBlock([string]$Name, [string]$Stage, [scriptblock]$Block) {
    $step = New-ValidationStep $Name $Stage
    $script:Validation.Current = $step
    Write-ValidationProgress -Force
    $status = 'passed'
    $detail = ''
    $preference = $ErrorActionPreference
    try {
        if ($PSVersionTable.PSVersion.Major -lt 7) { $ErrorActionPreference = 'Continue' }
        & $Block *>&1 | ForEach-Object { Add-ValidationLine $step "$_"; Write-ValidationProgress }
    } catch {
        $status = 'failed'
        $detail = $_.Exception.Message
        Add-ValidationLine $step "ERROR: $detail"
    } finally { $ErrorActionPreference = $preference }
    $script:Validation.Current = $null
    Complete-ValidationStep $step $status $detail
    return $status -eq 'passed'
}

# Every failure line with the indented lines below it (expected, observed), repeats counted.
function Get-ValidationFailures([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path)) { return @() }
    $pattern = '^\s*\|?\s*FAIL(ED)?\b|^MATRIX \d+ \S+ FAIL\b|^not ok\b|^\s*' + [char]0x2716 + ' |^\s*[\w.]*(Error|Exception):|\berror:|^ERROR:'
    $found = [ordered]@{}
    $last = $null
    $context = 0
    foreach ($line in [IO.File]::ReadLines($Path)) {
        if ($line -cmatch $pattern) {
            $last = $line.Trim()
            if ($found.Contains($last)) { $found[$last].Count++; $context = 0; continue }
            if ($found.Count -ge 100) { break }
            $found[$last] = [pscustomobject]@{ Text = $last; Count = 1; Context = @() }
            $context = 4
        } elseif ($context -gt 0 -and $line -match '^\s+\S|^(expected|actual|observed|got|value)\b') {
            $found[$last].Context += $line.TrimEnd()
            $context--
        } else { $context = 0 }
    }
    return @($found.Values)
}

$script:ValidationSources = @{
    'osl-tests' = 'tests\game_tests.cpp'; 'osl-tests-controls' = 'tests\button_remap_tests.cpp'
    'osl-tests-frame-rate' = 'tests\game_tests.cpp'; 'osl-tests-title-exit' = 'tests\game_tests.cpp'
    'osl-runtime-tests' = 'tests\runtime_sync_tests.c'; 'osl-runtime-overlay-tests' = 'tests\runtime_file_overlay_tests.c'
    'osl-runtime-overlay-tests-telemetry' = 'tests\runtime_file_overlay_tests.c'; 'osl-text-tests' = 'tests\text_translation_tests.cpp'
    'osl-shop-tests' = 'tests\shop_sale_tests.cpp'; 'osl-window-tests' = 'tests\window_fit_tests.cpp'
    'osl-runtime-stability-tests-audio' = 'tests\runtime_stability_tests.cpp'
    'osl-runtime-stability-tests-pipeline' = 'tests\runtime_stability_tests.cpp'
    'osl-runtime-stability-tests-toolchain' = 'tests\runtime_stability_tests.cpp'
    'patch-workflow' = 'tests\patch_workflow_tests.cmake'; 'appdir-check' = 'tools\test-appdir-check.sh'
}

function Get-ValidationSource([string]$Name) {
    if ($script:ValidationSources.ContainsKey($Name)) { return $script:ValidationSources[$Name] }
    $base = ($Name -replace '^osl-', '') -replace '-', '_'
    foreach ($candidate in "tests\$Name", "tests\$base.cpp", "tests\$base.c", "tests\$base.py", "tests\$Name.py") {
        if (Test-Path -LiteralPath (Join-Path $script:RepoRoot $candidate) -PathType Leaf) { return $candidate }
    }
    return ''
}

function Format-ValidationTime([double]$Seconds) {
    $span = [TimeSpan]::FromSeconds([Math]::Floor($Seconds))
    if ($span.TotalHours -ge 1) { return '{0}:{1:00}:{2:00}' -f [int][Math]::Floor($span.TotalHours), $span.Minutes, $span.Seconds }
    return '{0:00}:{1:00}' -f $span.Minutes, $span.Seconds
}

function Get-ValidationCount($Steps, [string[]]$States) {
    return @($Steps | Where-Object { $_.Status -in $States }).Count
}

function Get-ValidationProgressLines {
    $v = $script:Validation
    $done = $v.Results.Count
    $percent = [int][Math]::Floor(100 * [Math]::Min($done, $v.Total) / [Math]::Max($v.Total, 1))
    if (-not $v.Closed) { $percent = [Math]::Min($percent, 99) }
    $fill = [int][Math]::Floor($percent * 30 / 100)
    $running = @($v.Live | ForEach-Object { '{0} ({1} s)' -f $_.Tag.Name, [int]$_.Clock.Elapsed.TotalSeconds })
    $running += @($v.Open | ForEach-Object { '{0} ({1} s)' -f $_.Name, [int]$_.Clock.Elapsed.TotalSeconds })
    if ($v.Current) { $running += '{0} ({1} s)' -f $v.Current.Name, [int]$v.Current.Clock.Elapsed.TotalSeconds }
    $counts = 'Passed: {0} | Failed: {1}' -f (Get-ValidationCount $v.Results 'passed'), (Get-ValidationCount $v.Results 'failed', 'crashed', 'timeout')
    $blocked = Get-ValidationCount $v.Results 'blocked'
    if ($blocked) { $counts += " | Blocked: $blocked" }
    return @(
        '[{0}{1}] {2}%' -f ('=' * $fill), ('-' * (30 - $fill)), $percent
        "Stage: $($v.Stage)"
        "Running: $($running -join ', ')"
        "Completed: $done/$($v.Total)"
        $counts
        "Elapsed: $(Format-ValidationTime $v.Clock.Elapsed.TotalSeconds)")
}

# Interactive terminals redraw one area in place; other outputs only get a line a minute while a step runs.
function Write-ValidationProgress([switch]$Force) {
    $v = $script:Validation
    if (-not $v -or $v.Verbose) { return }
    $now = $v.Clock.Elapsed.TotalSeconds
    if ($v.Interactive) {
        if (-not $Force -and $now - $v.LastDraw -lt 0.25) { return }
        $width = 120
        try { $width = [Math]::Max(20, [Console]::WindowWidth - 1) } catch { $null = $_ }
        $escape = [char]27
        $text = if ($v.Drawn) { "$escape[$($v.Drawn)A`r" } else { '' }
        $lines = @(Get-ValidationProgressLines)
        foreach ($line in $lines) {
            if ($line.Length -gt $width) { $line = $line.Substring(0, $width - 3) + '...' }
            $text += "$escape[2K$line`n"
        }
        [Console]::Out.Write("$text$escape[0J")
        $v.Drawn = $lines.Count
    } elseif (-not $Force -and $now - $v.LastDraw -ge 60) {
        $lines = @(Get-ValidationProgressLines)
        [Console]::WriteLine("   $($lines[2]) | $($lines[5])")
    } else { return }
    $v.LastDraw = $now
}

function Get-ValidationStageState([string]$Stage) {
    $v = $script:Validation
    $steps = @($v.Results | Where-Object { $_.Stage -eq $Stage })
    if (Get-ValidationCount $steps $script:ValidationBadStates) { return 'FAIL' }
    if (Get-ValidationCount $steps 'interrupted') { return 'INTERRUPTED' }
    if (Get-ValidationCount $steps 'not run') { return 'INCOMPLETE' }
    if ($steps.Count) { return 'PASS' }
    return 'NOT RUN'
}

function Get-ValidationReport([string]$State, [int]$Shown = 100) {
    $v = $script:Validation
    $tests = @($v.Results | Where-Object { $_.Stage -ne 'Build' })
    "VALIDATION $State"
    ''
    if ($v.Header.Count) { $v.Header; '' }
    foreach ($stage in $v.Stages) { "${stage}: $(Get-ValidationStageState $stage)" }
    ''
    "Test suites: $($tests.Count)"
    'Passed: {0} | Failed: {1} | Crashed: {2} | Timed out: {3} | Blocked: {4} | Not run: {5} | Skipped: {6}' -f
        (Get-ValidationCount $tests 'passed'), (Get-ValidationCount $tests 'failed'), (Get-ValidationCount $tests 'crashed'),
        (Get-ValidationCount $tests 'timeout'), (Get-ValidationCount $tests 'blocked'), (Get-ValidationCount $tests 'not run'),
        (Get-ValidationCount $tests 'skipped')
    if ($v.Total -gt $v.Results.Count) { "Pending (never started): $($v.Total - $v.Results.Count) of $($v.Total) steps" }
    "Duration: $(Format-ValidationTime $v.Clock.Elapsed.TotalSeconds)"
    if ($v.Extra.Count) { ''; $v.Extra.ToArray() }
    $bad = @($v.Results | Where-Object { $_.Status -in 'failed', 'crashed', 'timeout', 'interrupted' })
    if ($bad.Count) {
        ''
        'FAILED TESTS'
        foreach ($step in $bad) {
            ''
            "$($step.Name)  ($($step.Status.ToUpperInvariant()), $($step.Stage))"
            $source = Get-ValidationSource $step.Name
            if ($source) { "  Source: $source" }
            "  Result: $($step.Detail)"
            "  Duration: $($step.Seconds) s"
            if ($step.Failures.Count) {
                $total = ($step.Failures | Measure-Object -Property Count -Sum).Sum
                "  Failure lines: $total"
                foreach ($failure in $step.Failures | Select-Object -First $Shown) {
                    $repeat = if ($failure.Count -gt 1) { "  (x$($failure.Count))" } else { '' }
                    "    $($failure.Text)$repeat"
                    foreach ($line in $failure.Context) { "      $($line.Trim())" }
                }
                if ($step.Failures.Count -gt $Shown) { "    ... $($step.Failures.Count - $Shown) more in summary.txt and the log" }
            } elseif (Test-Path -LiteralPath $step.Log) {
                '  Last output:'
                Get-Content -LiteralPath $step.Log -Tail 8 -Encoding UTF8 | ForEach-Object { "    $_" }
            }
            "  Log: $($step.Log)"
        }
    }
    $skipped = @($v.Results | Where-Object { $_.Status -in 'blocked', 'not run', 'skipped' })
    if ($skipped.Count) {
        ''
        'NOT EXECUTED'
        foreach ($step in $skipped) {
            "  [$($step.Status)] $($step.Name): $($step.Detail)"
            if ($step.Log -and (Test-Path -LiteralPath $step.Log)) { "      Log: $($step.Log)" }
        }
    }
    ''
    "Summary: $(Join-Path $v.Directory 'summary.txt')"
    "Full log: $(Join-Path $v.Directory 'validation.log')"
}

function Write-ValidationFiles([string]$State) {
    $v = $script:Validation
    $utf8 = New-Object Text.UTF8Encoding($false)
    $summary = Join-Path $v.Directory 'summary.txt'
    [IO.File]::WriteAllLines($summary, [string[]]@(Get-ValidationReport $State), $utf8)
    $json = [ordered]@{
        title = $v.Title; run = @($v.Header); result = $State; total = $v.Total; completed = $v.Results.Count
        seconds = [Math]::Round($v.Clock.Elapsed.TotalSeconds, 1); notes = $v.Extra.ToArray()
        steps = @($v.Results | ForEach-Object {
            [ordered]@{ name = $_.Name; stage = $_.Stage; status = $_.Status; exitCode = $_.Code; seconds = $_.Seconds; detail = $_.Detail
                        source = (Get-ValidationSource $_.Name); log = $_.Log; failures = @($_.Failures) } })
    }
    [IO.File]::WriteAllText((Join-Path $v.Directory 'summary.json'), (ConvertTo-Json $json -Depth 6), $utf8)
    foreach ($name in 'summary.txt', 'validation.log') {
        try { [IO.File]::Copy((Join-Path $v.Directory $name), (Join-Path $v.Latest $name), $true) } catch { $null = $_ }
    }
}

# Ends the run, also from a finally block after Ctrl+C: stops only this run's processes and returns 0 passed, 1 failed or
# interrupted, 2 incomplete.
function Complete-Validation([switch]$Interrupted) {
    $v = $script:Validation
    foreach ($job in $v.Live.ToArray()) {
        if ($job.Process) { Stop-TestProcessTree $job.Process }
        $null = Read-TestProcess $job
        $null = Complete-TestProcess $job
        $null = $v.Live.Remove($job)
        Complete-ValidationStep $job.Tag 'interrupted' 'the run was stopped before it ended'
    }
    foreach ($step in $v.Open.ToArray()) { Complete-ValidationStep $step 'interrupted' 'the run was stopped before it ended' }
    if ($v.Current) {
        $step = $v.Current
        $v.Current = $null
        Complete-ValidationStep $step 'interrupted' 'the run was stopped before it ended'
    }
    $states = @($v.Stages | ForEach-Object { Get-ValidationStageState $_ })
    $state = if ($Interrupted) { 'INTERRUPTED' }
             elseif ($states -contains 'FAIL') { 'FAILED' }
             elseif ($states -contains 'INCOMPLETE' -or $states -contains 'NOT RUN' -or $v.Total -gt $v.Results.Count) { 'INCOMPLETE' }
             else { 'PASSED' }
    $v.Closed = $true
    Write-ValidationProgress -Force
    Write-ValidationFiles $state
    [Console]::WriteLine('')
    foreach ($line in Get-ValidationReport $state 25) { [Console]::WriteLine($line) }
    $v.Log.Dispose()
    foreach ($log in $v.Logs.Values) { $log.Dispose() }
    try { [Console]::OutputEncoding = $v.Encoding } catch { $null = $_ }
    return @{ PASSED = 0; FAILED = 1; INTERRUPTED = 1; INCOMPLETE = 2 }[$state]
}

# Build steps. After a failed build only the targets a real ninja run confirms as built may run; a timed out build
# confirms nothing.
function Get-StaleTargets([string]$BuildDir, [string[]]$Targets, [int]$Seconds = 1800) {
    return @(foreach ($target in $Targets) {
        $job = Start-TestProcess $target 'ninja' @('-C', $BuildDir, $target) $Seconds -SharedTemporary
        $job.OnLine = { }
        while (Read-TestProcess $job) { Wait-TestOutput @($job) }
        if ((Complete-TestProcess $job).Status -ne 'passed') { $target }
    })
}

function Invoke-ValidationBuild([string]$Name, [string]$Stage, [string]$BuildDir, [string[]]$Targets) {
    $arguments = @('-C', $BuildDir, '-k', '0') + $Targets
    $step = Invoke-ValidationStep $Name $Stage 'ninja' $arguments $script:ValidationBuildSeconds @{ SharedTemporary = $true }
    if ($step.Status -ne 'passed') {
        $stale = if ($step.Status -eq 'timeout') { @($Targets) } else { @(Get-StaleTargets $BuildDir $Targets) }
        foreach ($target in $Targets) {
            $line = if ($stale -contains $target) { 'NOT BUILT, its old program will not run' } else { 'built, up to date' }
            Add-ValidationStageLine $Stage "[$Name] $target`: $line"
        }
        $script:ValidationStale = @($script:ValidationStale + $stale | Select-Object -Unique)
    }
    return $step
}
