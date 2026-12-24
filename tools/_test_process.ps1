# Runs the test executables of tools\test.ps1 so that a suite which fails, crashes, times out or never starts is named, with
# its exit code and last output, and never ends the script without a result. Each program gets a temporary folder of its
# own in TMP, TEMP and TMPDIR. Works in Windows PowerShell 5.1 and PowerShell 7.

. (Join-Path (Split-Path $PSScriptRoot -Parent) 'tests\support\test_temp_dir.ps1')

$script:DefaultTestSeconds = 600
$script:TestTailLines = 40

$script:ExceptionNames = @{
    'C0000005' = 'access violation'
    'C000001D' = 'illegal instruction'
    'C0000025' = 'noncontinuable exception'
    'C0000094' = 'integer divide by zero'
    'C00000FD' = 'stack overflow'
    'C0000135' = 'a required DLL was not found'
    'C0000139' = 'entry point not found in a DLL'
    'C0000142' = 'DLL initialization failed'
    'C0000374' = 'heap corruption'
    'C0000409' = 'fast fail (stack buffer overrun or abort)'
    'C000013A' = 'interrupted (Ctrl+C)'
    '80000003' = 'breakpoint'
}

function Format-ExitCode([long]$Code) {
    $unsigned = [uint32]($Code -band 0xFFFFFFFFL)
    $text = 'exit code {0}, 0x{1:X8}' -f $Code, $unsigned
    $key = '{0:X8}' -f $unsigned
    if ($script:ExceptionNames.ContainsKey($key)) { $text += ' (Windows exception: ' + $script:ExceptionNames[$key] + ')' }
    $text
}

function ConvertTo-TestArgumentString([string[]]$Arguments) {
    ($Arguments | ForEach-Object { if ($_ -match '[\s"]' -or $_ -eq '') { '"' + ($_ -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"' } else { $_ } }) -join ' '
}

# Only the processes this run started: the test and everything it started.
function Stop-TestProcessTree([System.Diagnostics.Process]$Process) {
    try { if (-not $Process.HasExited) { & taskkill.exe /PID $Process.Id /T /F *> $null } } catch { $null = $_ }
    try { if (-not $Process.HasExited) { $Process.Kill() } } catch { $null = $_ }
}

# A folder the cleanup refuses (a link or a locked file left inside) is kept and named.
function Remove-RunTemporaryFolder($Temporary) {
    if (-not (Test-Path -LiteralPath $Temporary.Path)) { return }
    try { Remove-TestTempDirectory $Temporary }
    catch { Write-Host "  temporary folder kept: $($Temporary.Path) ($($_.Exception.Message))" -ForegroundColor Yellow }
}

# A started test program. Read-TestProcess moves its output to OnLine (the console without one) until it ends or exceeds
# its limit, so several can run at once; Complete-TestProcess returns the result.
function Start-TestProcess([string]$Name, [string]$File, [string[]]$Arguments = @(), [int]$TimeoutSeconds = $script:DefaultTestSeconds,
                           [string]$WorkingDirectory = '', [hashtable]$Environment = @{}, [switch]$SharedTemporary) {
    $job = @{ Process = $null; Temporary = $null; TimedOut = $false; OnLine = $null; Tag = $null; Timeout = $TimeoutSeconds
              Clock = [System.Diagnostics.Stopwatch]::StartNew(); Tail = New-Object System.Collections.Generic.Queue[string]
              Readers = @(); Pending = @($null, $null)
              Result = [pscustomobject]@{ Name = $Name; Code = -1; Status = 'not started'; Seconds = 0.0; Tail = @(); Detail = '' } }
    if (-not (Test-Path -LiteralPath $File -PathType Leaf) -and -not (Get-Command $File -ErrorAction SilentlyContinue)) {
        $job.Result.Detail = "the program was not found: $File"
        return $job
    }
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $File
    $info.Arguments = ConvertTo-TestArgumentString $Arguments
    if ($WorkingDirectory) { $info.WorkingDirectory = $WorkingDirectory }
    $info.UseShellExecute = $false
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.StandardOutputEncoding = New-Object System.Text.UTF8Encoding($false)
    $info.StandardErrorEncoding = New-Object System.Text.UTF8Encoding($false)
    $info.CreateNoWindow = $true
    if (-not $SharedTemporary) {
        try { $job.Temporary = New-TestTempDirectory 'osl-run' (Split-Path $PSScriptRoot -Parent) }
        catch {
            $job.Result.Detail = "no isolated temporary folder: $($_.Exception.Message)"
            return $job
        }
        foreach ($variable in 'TMP', 'TEMP', 'TMPDIR') { $info.EnvironmentVariables[$variable] = $job.Temporary.Path }
    }
    foreach ($variable in $Environment.Keys) { $info.EnvironmentVariables[$variable] = [string]$Environment[$variable] }
    try { $job.Process = [System.Diagnostics.Process]::Start($info) }
    catch {
        $job.Result.Detail = "could not start ${File}: $($_.Exception.Message)"
        if ($job.Temporary) { Remove-RunTemporaryFolder $job.Temporary }
        return $job
    }
    $job.Readers = @($job.Process.StandardOutput, $job.Process.StandardError)
    $job.Pending = @($job.Readers[0].ReadLineAsync(), $job.Readers[1].ReadLineAsync())
    return $job
}

# True while the program is still running or has output to read.
function Read-TestProcess($Job) {
    if (-not $Job.Process -or $Job.TimedOut) { return $false }
    foreach ($slot in 0, 1) {
        for ($count = 0; $count -lt 500 -and $Job.Pending[$slot] -and $Job.Pending[$slot].IsCompleted; $count++) {
            $line = $Job.Pending[$slot].Result
            if ($null -eq $line) { $Job.Pending[$slot] = $null; break }
            $Job.Pending[$slot] = $Job.Readers[$slot].ReadLineAsync()
            if ($Job.OnLine) { & $Job.OnLine $line $Job } else { Write-Host $line }
            $Job.Tail.Enqueue($line)
            while ($Job.Tail.Count -gt $script:TestTailLines) { $null = $Job.Tail.Dequeue() }
        }
    }
    if (-not ($Job.Pending[0] -or $Job.Pending[1]) -and $Job.Process.HasExited) { $Job.Clock.Stop(); return $false }
    if ($Job.Clock.Elapsed.TotalSeconds -ge $Job.Timeout) {
        $Job.TimedOut = $true
        Stop-TestProcessTree $Job.Process
        return $false
    }
    return $true
}

function Wait-TestOutput($Jobs, [int]$Milliseconds = 200) {
    $active = @(foreach ($job in $Jobs) { $job.Pending | Where-Object { $_ } })
    if ($active.Count) { $null = [System.Threading.Tasks.Task]::WaitAny([System.Threading.Tasks.Task[]]$active, $Milliseconds) }
    else { Start-Sleep -Milliseconds 20 }
}

function Complete-TestProcess($Job) {
    $result = $Job.Result
    if (-not $Job.Process) { return $result }
    $result.Seconds = [Math]::Round($Job.Clock.Elapsed.TotalSeconds, 1)
    $result.Tail = $Job.Tail.ToArray()
    if ($Job.TimedOut) {
        $null = $Job.Process.WaitForExit(5000)
        $result.Status = 'timeout'
        $result.Detail = "no result within $($Job.Timeout) s; the process and its children were stopped"
    } elseif (-not $Job.Process.HasExited) {
        Stop-TestProcessTree $Job.Process
        $result.Status = 'interrupted'
        $result.Detail = 'stopped before it ended'
    } else {
        $Job.Process.WaitForExit()
        $result.Code = $Job.Process.ExitCode
        $unsigned = [uint32]($result.Code -band 0xFFFFFFFFL)
        $result.Status = if ($result.Code -eq 0) { 'passed' } elseif ($unsigned -ge [uint32]3221225472 -or $unsigned -eq [uint32]2147483651) { 'crashed' } else { 'failed' }
        $result.Detail = Format-ExitCode $result.Code
    }
    $Job.Process.Dispose()
    $Job.Process = $null
    if ($Job.Temporary) { Remove-RunTemporaryFolder $Job.Temporary }
    $result
}
