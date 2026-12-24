# The game run of tools\build.ps1 -Run: starts the executable and names the run log it wrote. Dot-sourced after _common.ps1.

# The folder the run log goes to: --logs of the loader arguments, else the default.
function Get-RuntimeLogsDirectory([string]$Default, [string]$LoaderDirectory, [string[]]$Arguments = @()) {
    $index = [array]::LastIndexOf($Arguments, '--logs')
    if ($index -lt 0 -or $index + 1 -ge $Arguments.Count) { return $Default }
    $directory = $Arguments[$index + 1]
    if (-not [IO.Path]::IsPathRooted($directory)) { $directory = Join-Path $LoaderDirectory $directory }
    return [IO.Path]::GetFullPath($directory)
}

function Get-RuntimeLogs([string]$Directory) {
    return @(Get-ChildItem -LiteralPath $Directory -File -Filter 'odin_sphere_leifthrasir_*.log' -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^odin_sphere_leifthrasir_\d+\.log$' } | Sort-Object { [long]($_.Name -replace '\D') })
}

# The logs this run wrote: the --log file, else the numbered logs that were not there before it.
function Get-RunLogs([string]$Directory, [string]$LoaderDirectory, [string[]]$Arguments, [string[]]$Before, [DateTime]$Started) {
    $index = [array]::LastIndexOf($Arguments, '--log')
    if ($index -lt 0 -or $index + 1 -ge $Arguments.Count) {
        return @(Get-RuntimeLogs $Directory | Where-Object { $Before -notcontains $_.Name })
    }
    $file = $Arguments[$index + 1]
    if (-not [IO.Path]::IsPathRooted($file)) { $file = Join-Path $LoaderDirectory $file }
    return @(Get-Item -LiteralPath $file -ErrorAction SilentlyContinue | Where-Object { $_.LastWriteTimeUtc -ge $Started.AddSeconds(-2) })
}

# Runs the executable in its own folder and returns its exit code. Quiet keeps the echoed log out of the terminal.
function Invoke-GameProcess([string]$Loader, [string[]]$Arguments, [bool]$Quiet, [int]$TimeoutSeconds) {
    Push-Location (Split-Path $Loader -Parent)
    try {
        if ($TimeoutSeconds -gt 0) {
            $process = Start-Process -FilePath $Loader -ArgumentList (ConvertTo-TestArgumentString $Arguments) -NoNewWindow -PassThru
            $null = $process.Handle # keeps the exit code readable after the process ends
            if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
                Write-Warn "Stopping $(Split-Path $Loader -Leaf) after $TimeoutSeconds seconds"
                $process.Kill()
                $process.WaitForExit()
            }
            return $process.ExitCode
        }
        if (-not $Quiet) {
            # The call operator waits for a Windows-subsystem program only when its output is piped.
            & $Loader @Arguments | Out-Host
            return $LASTEXITCODE
        }
        # The runtime echoes its log to the stdout it inherits; NUL keeps that out of the terminal.
        # Start-Process rejects equal RedirectStandardOutput/RedirectStandardError strings, so stderr uses the device path form of the same NUL device.
        $start = @{ FilePath = $Loader; ArgumentList = (ConvertTo-TestArgumentString $Arguments); NoNewWindow = $true; Wait = $true
                    PassThru = $true; RedirectStandardOutput = 'NUL'; RedirectStandardError = '\\.\NUL' }
        return (Start-Process @start).ExitCode
    }
    finally { Pop-Location }
}
