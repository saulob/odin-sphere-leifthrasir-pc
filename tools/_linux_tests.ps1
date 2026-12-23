# The Windows side of tools\test.ps1 -Linux: finds UbuntuBuild, writes the plan of tools\_test_linux.sh and turns its
# markers into validation steps. Dot-sourced after _common.ps1, _test_process.ps1 and _validation.ps1.

$script:LinuxDistroName = 'UbuntuBuild'
$script:LinuxStartSeconds = 1200
$script:LinuxEndGraceSeconds = 60

function Invoke-Wsl([string[]]$Arguments, [int]$Seconds = 120) {
    $info = New-Object System.Diagnostics.ProcessStartInfo('wsl.exe')
    $info.Arguments = ConvertTo-TestArgumentString $Arguments
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $true
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = New-Object Text.UTF8Encoding($false)
    $info.StandardErrorEncoding = New-Object Text.UTF8Encoding($false)
    $info.EnvironmentVariables['WSL_UTF8'] = '1'
    $process = [Diagnostics.Process]::Start($info)
    $process.StandardInput.Close()
    $output = $process.StandardOutput.ReadToEndAsync()
    $errors = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit($Seconds * 1000)) {
        Stop-TestProcessTree $process
        return @{ Code = -1; Lines = @(); Error = "wsl.exe did not answer within $Seconds s" }
    }
    return @{ Code = $process.ExitCode; Error = $errors.Result.Trim()
              Lines = @(($output.Result -replace "`0", '') -split '\r?\n' | Where-Object { $_.Trim() }) }
}

# The distribution's name, or why the Linux tests cannot run.
function Get-LinuxTarget([string]$Name = $script:LinuxDistroName) {
    if (-not (Get-Command wsl.exe -ErrorAction SilentlyContinue)) { return @{ Distro = ''; Problem = 'WSL is not installed' } }
    $list = Invoke-Wsl @('-l', '-q')
    if ($list.Code -ne 0) { return @{ Distro = ''; Problem = "wsl.exe could not list the distributions: $($list.Error)" } }
    if (@($list.Lines | ForEach-Object { $_.Trim() }) -notcontains $Name) {
        return @{ Distro = ''; Problem = "the WSL distribution $Name is not registered (docs\LINUX.md)" }
    }
    return @{ Distro = $Name; Problem = '' }
}

function ConvertTo-LinuxPath([string]$Distro, [string]$Path) {
    if ($Path.StartsWith('/')) { return $Path }
    $result = Invoke-Wsl @('-d', $Distro, '--exec', 'wslpath', '-a', '-u', $Path)
    if ($result.Code -ne 0 -or -not $result.Lines.Count) { throw "no Linux path for ${Path}: $($result.Error)" }
    return $result.Lines[0]
}

function ConvertTo-LinuxPathList([string]$Distro, [string]$List) {
    return (@($List -split ';' | Where-Object { $_ } | ForEach-Object { ConvertTo-LinuxPath $Distro $_ }) -join ';')
}

function Write-LinuxPlan([string]$Path, [hashtable]$Environment, $Steps) {
    $lines = @(foreach ($name in $Environment.Keys) { "env`t$name`t$($Environment[$name])" })
    $lines += @(foreach ($step in $Steps) {
        $target = if ($step.Target) { $step.Target } else { '-' }
        (@('step', $step.Name, $target, "$($step.Seconds)", $step.Directory) + $step.Command) -join "`t"
    })
    [IO.File]::WriteAllText($Path, ($lines -join "`n") + "`n", (New-Object Text.UTF8Encoding($false)))
}

# Ends only the Linux processes of this run: killing wsl.exe alone can leave them running.
function Stop-LinuxOwned([string]$Distro, [string]$Owner) {
    if (-not $Distro -or $Owner -notmatch '^[0-9a-f]{32}$') { return }
    $script = 'list() { for f in /proc/[0-9]*/environ; do p=${f%/environ}; p=${p#/proc/}; [ $p = $$ ] && continue; ' +
        'grep -qsz "^OSL_RUN_OWNER=$1" $f && echo $p; done; }; pids=$(list $1); [ -z "$pids" ] && exit 0; ' +
        'kill -TERM $pids 2>/dev/null; sleep 2; pids=$(list $1); [ -z "$pids" ] || kill -KILL $pids 2>/dev/null; exit 0'
    try { $null = Invoke-Wsl @('-d', $Distro, '--exec', 'bash', '-c', $script, 'osl-stop', $Owner) 30 }
    catch { Write-Warning "Linux processes of this run could not be stopped: $($_.Exception.Message)" }
}

function Get-LinuxStepResult([int]$Code, [double]$Seconds, [int]$Limit) {
    if ($Code -eq 0) { return @{ Status = 'passed'; Detail = 'exit code 0' } }
    if ($Code -eq 77) { return @{ Status = 'not run'; Detail = 'exit code 77' } }
    if ($Code -eq 124 -or ($Code -eq 137 -and $Seconds -ge $Limit)) {
        return @{ Status = 'timeout'; Detail = "no result within $Limit s; the process and its children were stopped" }
    }
    if ($Code -in 126, 127) { return @{ Status = 'failed'; Detail = "exit code $Code (the program could not be started)" } }
    if ($Code -gt 128) { return @{ Status = 'crashed'; Detail = "exit code $Code (signal $($Code - 128))" } }
    return @{ Status = 'failed'; Detail = "exit code $Code" }
}

function Open-LinuxStep($State, [string]$Name) {
    $plan = $State.Plan[$Name]
    $stage = if ($plan) { 'Standard tests' } else { 'Build' }
    $step = New-ValidationStep $Name $stage
    if ($plan) {
        Add-ValidationLine $step "> $($plan.Command -join ' ')"
        $step.Judge = $plan.Judge
    }
    $script:Validation.Open.Add($step)
    $State.Open[$Name] = $step
    Write-ValidationProgress -Force
}

function Close-LinuxStep($State, [string]$Name, [string]$Status, [string]$Detail, $Code, $Seconds) {
    $step = $State.Open[$Name]
    $State.Open.Remove($Name)
    Complete-JudgedStep $step $Status $Detail $Code $Seconds
    $State.Done[$Name] = $step
}

function Skip-LinuxStep($State, [string]$Name, [string]$Status, [string]$Detail) {
    if ($State.Done.ContainsKey($Name)) { return }
    $stage = if ($State.Plan.Contains($Name)) { 'Standard tests' } else { 'Build' }
    Add-ValidationSkip $Name $stage $Status $Detail
    $State.Done[$Name] = $script:Validation.Results[$script:Validation.Results.Count - 1]
}

function Read-LinuxMarker($State, [string]$Line) {
    if ($Line -match '^@@O\|([^|]+)\|(.*)$' -and $State.Open.ContainsKey($Matches[1])) {
        Add-ValidationLine $State.Open[$Matches[1]] $Matches[2]
    } elseif ($Line -match '^@@B\|([^|]+)$') {
        if (-not $State.Open.ContainsKey($Matches[1])) { Open-LinuxStep $State $Matches[1] }
    } elseif ($Line -match '^@@E\|([^|]+)\|(\d+)\|(\d+)$' -and $State.Open.ContainsKey($Matches[1])) {
        $name = $Matches[1]
        $code = [int]$Matches[2]
        $seconds = [Math]::Round([long]$Matches[3] / 1000, 1)
        $limit = if ($State.Plan.Contains($name)) { $State.Plan[$name].Seconds } else { $script:ValidationBuildSeconds }
        $result = Get-LinuxStepResult $code $seconds $limit
        Close-LinuxStep $State $name $result.Status $result.Detail $code $seconds
    } elseif ($Line -match '^@@S\|([^|]+)\|([^|]+)\|(.*)$') {
        Skip-LinuxStep $State $Matches[1] $Matches[2] $Matches[3]
    } elseif ($Line -eq '@@DONE') {
        $State.Finished = $true
    } else {
        Add-ValidationStageLine 'Build' "[linux] $Line"
    }
}

function Get-LinuxStuckStep($State) {
    foreach ($name in @($State.Open.Keys)) {
        $limit = if ($State.Plan.Contains($name)) { $State.Plan[$name].Seconds } else { $script:ValidationBuildSeconds }
        if ($State.Open[$name].Clock.Elapsed.TotalSeconds -gt $limit + $script:LinuxEndGraceSeconds) { return $name }
    }
}

# Runs the runner (any program that prints its markers) and returns the finished step of every plan and build name.
function Invoke-LinuxRunner([string]$File, [string[]]$Arguments, $Steps, [string[]]$BuildSteps = @(), [string]$Distro = '') {
    $owner = [guid]::NewGuid().ToString('N')
    $state = @{ Plan = [ordered]@{}; Open = @{}; Done = @{}; Finished = $false }
    $limit = $script:LinuxStartSeconds + $script:ValidationBuildSeconds
    foreach ($step in $Steps) {
        $state.Plan[$step.Name] = $step
        $limit += $step.Seconds + $script:LinuxEndGraceSeconds
    }
    $environment = @{ NO_COLOR = '1'; WSL_UTF8 = '1'; OSL_RUN_OWNER = $owner
                      WSLENV = (@($env:WSLENV, 'OSL_RUN_OWNER/u', 'NO_COLOR/u') | Where-Object { $_ }) -join ':' }
    # ub-run fails before the runner prints anything; its message belongs to the environment step.
    if ($BuildSteps.Count) { Open-LinuxStep $state $BuildSteps[0] }
    $job = Start-TestProcess 'linux-runner' $File $Arguments $limit $script:RepoRoot $environment -SharedTemporary
    $job.Tag = $state
    $job.OnLine = {
        param($line, $job)
        if ($line -notmatch '^@@' -and $job.Tag.Open.ContainsKey('linux-environment')) { Add-ValidationLine $job.Tag.Open['linux-environment'] $line }
        else { Read-LinuxMarker $job.Tag $line }
    }
    $stuck = ''
    $ended = $false
    try {
        while (Read-TestProcess $job) {
            $stuck = Get-LinuxStuckStep $state
            if ($stuck) { Stop-TestProcessTree $job.Process; break }
            Wait-TestOutput @($job)
            Write-ValidationProgress
        }
        $ended = $true
    } finally {
        if (-not $ended -or $stuck -or $job.TimedOut) {
            if ($job.Process) { Stop-TestProcessTree $job.Process }
            Stop-LinuxOwned $Distro $owner
        }
    }
    $result = Complete-TestProcess $job
    $why = if ($result.Status -eq 'not started') { $result.Detail }
           elseif ($stuck) { "$stuck did not end in time, so the Linux run was stopped" }
           else { "the Linux runner ended before this finished (runner $($result.Detail))" }
    foreach ($name in @($state.Open.Keys)) {
        $status = if ($name -eq $stuck) { 'timeout' } else { 'failed' }
        Close-LinuxStep $state $name $status $why $null $null
    }
    foreach ($name in @($BuildSteps) + @($state.Plan.Keys)) {
        $missing = if ($state.Finished) { 'the Linux runner never reported it' } else { $why }
        Skip-LinuxStep $state $name 'blocked' $missing
    }
    return $state.Done
}
