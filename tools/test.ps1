<#
.SYNOPSIS
  Builds and runs the focused headless tests: no window, no game launch, no audio, no Internet.
.DESCRIPTION
  -Linux runs the same groups in the WSL distribution UbuntuBuild (tools\_test_linux.sh under ub-run, in build\cmake\linux,
  which it configures itself); tests that only exist on one platform are named in the report, never counted as passed.
  OSL_SAVE_CORPUS is forwarded with its paths converted.

  On Windows it needs the build configured once by tools\build.ps1. Only the test targets of the chosen groups are built, incrementally
  in the existing build folder (never cleaned); the game executable, the launcher and the video core are not rebuilt.
  A test whose target did not build fails without running, so an older executable can never pass in its place.

  Every test runs even after one fails. A step that cannot run here is skipped with the reason; checks a test leaves out
  are listed as notes. Nothing passes unless it ran.

  Every run writes build\logs\validation\run_NNN (validation.log, summary.txt, summary.json, build.log, tests.log, one log
  per step in suites\ and, with -Linux, linux-plan.tsv); latest\ holds the newest summary.txt and validation.log. The terminal shows the progress area
  and the final report. Exit code: 0 everything that ran passed, 1 a failure or interruption, 2 incomplete.

  The Features group also proves the title menu's Exit Game art: for every build of SupportedBuilds and every text
  language, the shipped title patch applied to the prepared original archives (read only; patch cycles run on temporary
  copies) must show the whole localized label in the Refined and Classic menus, never INSTALL, through prompt switching,
  rollback and the replacement of the 0.2.3 English layer. A build or language without prepared title archives is DATA
  UNAVAILABLE, never PASS; its structure is still proved on synthetic archives of its own data files, and art the patch
  was not made for must leave the Exit Game row off. Portuguese (Brazil) applies localization\pt-BR\visual\title-exit-ptbr.dcpx
  over the English layer and must show SAIR DO JOGO. Python 3 with numpy, scipy and Pillow is required (OSL_PYTHON names
  an interpreter; tools\setup.ps1 -InstallPython installs them into .venv); without it the step FAILS.

  The tests use synthetic data in temporary folders. The network tests talk to a loopback server of their own. The Bug
  Report service tests run in Node on a disposable in-memory database and load the exact request the launcher's own test
  built (build\cmake\clang64\bin\bug-report-request.json); that file is deleted before the Launcher group runs, so a
  request left by an earlier run is never used.
.PARAMETER Group
  Runtime, RuntimeStability, SaveData, CPU, Packages, Controls, Shop, Launcher, Updater, Features, Graphics, or All (the default). Several can be given.
.PARAMETER Linux
  Runs the tests in UbuntuBuild instead of on Windows.
.PARAMETER Test
  Runs only the steps of the chosen groups whose names match one of these wildcards (see -List).
.PARAMETER List
  Lists the groups, their steps and the platforms of each, and runs nothing.
.PARAMETER Jobs
  Test programs run side by side, 1 (the default) to 4. Builds and the script steps run alone.
.PARAMETER TimeoutSeconds
  Fails a test that runs longer than this: 300 by default, 900 with -Linux, where the checkout is read through WSL.
.PARAMETER Verbose
  Also prints every log line.
.EXAMPLE
  .\tools\test.ps1
  .\tools\test.ps1 -Group Launcher
  .\tools\test.ps1 -Group Updater,Runtime
  .\tools\test.ps1 -Linux -Group SaveData,Controls
  .\tools\test.ps1 -Test osl-save*
  .\tools\test.ps1 -List
#>
[CmdletBinding()]
param(
    [string[]]$Group = @('All'),
    [int]$TimeoutSeconds = 300,
    [switch]$Linux,
    [string[]]$Test = @(),
    [switch]$List,
    [int]$Jobs = 1
)

. (Join-Path $PSScriptRoot '_common.ps1')
. (Join-Path $PSScriptRoot '_test_process.ps1')
. (Join-Path $PSScriptRoot '_validation.ps1')
. (Join-Path $PSScriptRoot '_linux_tests.ps1')
$showVerbose = [bool]($PSBoundParameters.ContainsKey('Verbose') -and $PSBoundParameters['Verbose'])
$VerbosePreference = 'SilentlyContinue'
$root = $script:RepoRoot
$buildDir = Join-Path $root 'build\cmake\clang64'
$groupOrder = @('Runtime', 'RuntimeStability', 'SaveData', 'CPU', 'Packages', 'Controls', 'Shop', 'Launcher', 'Updater', 'Features', 'Graphics')
# powershell -File passes "-Group A,B" as one string.
$Group = @($Group | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
foreach ($name in $Group) {
    if ($name -ne 'All' -and $groupOrder -notcontains $name) { Stop-Tool "Unknown group '$name'. Groups: All, $($groupOrder -join ', ')." }
}
$Test = @($Test | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if ($Linux -and -not $PSBoundParameters.ContainsKey('TimeoutSeconds')) { $TimeoutSeconds = 900 }
if ($Jobs -lt 1 -or $Jobs -gt 4) { Stop-Tool '-Jobs takes 1 to 4.' }
$platform = if ($Linux) { 'Linux' } else { 'Windows' }

function Step([string]$GroupName, [string]$Title, [string]$Name, [string]$Target = '', [scriptblock]$Block = $null,
              [string[]]$Expect = @(), [int]$Count = 1, [string[]]$Arguments = @(), [string]$Only = '', [string]$Why = '',
              [string[]]$Command = @()) {
    if (-not $Name) { $Name = $Target }
    [pscustomobject]@{ Group = $GroupName; Title = $Title; Name = $Name; Target = $Target; Block = $Block; Expect = $Expect
                       Count = $Count; Arguments = $Arguments; Only = $Only; Why = $Why; Command = $Command; Results = @() }
}

$notes = @{}
$currentGroup = ''
function Add-Note([string]$Text) {
    if (-not $notes.ContainsKey($script:currentGroup)) { $notes[$script:currentGroup] = New-Object System.Collections.Generic.List[string] }
    $notes[$script:currentGroup].Add($Text)
}

function Invoke-TestStep([string]$Name, [string]$File, [string[]]$Arguments = @(), [string]$Directory = $root,
                         [int]$Seconds = $TimeoutSeconds, [hashtable]$Options = @{}) {
    $Options.Directory = $Directory
    return Invoke-ValidationStep $Name 'Standard tests' $File $Arguments $Seconds $Options
}

function New-ExpectJudge([string[]]$Expect) {
    return {
        param($log)
        $text = [IO.File]::ReadAllText($log) -replace "`r", ''
        foreach ($pattern in $Expect) { if ($text -notmatch $pattern) { return "expected output not found: $pattern" } }
    }.GetNewClosure()
}

# The running program, or nothing when its target did not build.
function Start-TestExe([string]$Name, [string]$Target, [string[]]$Expect = @(), [string[]]$Arguments = @()) {
    if ($script:ValidationStale -contains $Target) {
        Add-ValidationSkip $Name 'Standard tests' 'blocked' "$Target did not build (see build.log), so the old program was not run"
        return
    }
    $bin = Join-Path $buildDir 'bin'
    $options = @{ Directory = $bin }
    if ($Expect.Count) { $options.Judge = New-ExpectJudge $Expect }
    return Start-ValidationStep $Name 'Standard tests' (Join-Path $bin "$Target.exe") $Arguments $TimeoutSeconds $options
}

function Add-LogNotes([string]$Log) {
    Select-String -LiteralPath $Log -Pattern '^(skipped|not covered|note):' | ForEach-Object { Add-Note $_.Line }
}

function Invoke-TestExe([string]$Name, [string]$Target, [string[]]$Expect = @(), [string[]]$Arguments = @()) {
    $job = Start-TestExe $Name $Target $Expect $Arguments
    if ($job) { Add-LogNotes (Wait-ValidationStep $job).Log }
}

function Invoke-PowerShellScript([string]$Name, [string]$Relative, [string[]]$Arguments = @()) {
    # The same PowerShell as this run: Windows PowerShell started from PowerShell 7 cannot load its own modules.
    $shell = (Get-Process -Id $PID).Path
    $null = Invoke-TestStep $Name $shell (@('-NoProfile', '-NonInteractive', '-ExecutionPolicy', 'Bypass', '-File', (Join-Path $root $Relative)) + $Arguments)
}

function Invoke-PatchWorkflow {
    $temp = (Join-Path $buildDir 'patch-workflow-tests').Replace('\', '/')
    $null = Invoke-TestStep 'patch-workflow' 'cmake' @("-DOSL_TEST_DIR=$temp", '-P', (Join-Path $root 'tests\patch_workflow_tests.cmake'))
}

function Invoke-ProfileTests {
    $python = Get-Python
    if (-not $python) { Add-ValidationSkip 'game-profiles' 'Standard tests' 'failed' 'Python 3 not found (tools\setup.ps1 installs it)'; return }
    $null = Invoke-TestStep 'game-profiles' $python.Exe (@($python.Args) + @('-I', (Join-Path $root 'tests\game_profiles_tests.py')))
}

$requestFile = Join-Path $buildDir 'bin\bug-report-request.json'

# The localization tools: unit checks, the committed corpus and maps, then the text containers of every prepared game
# parsed and rebuilt byte for byte (a build without prepared files is reported, not passed).
function Get-LocalizationRuns {
    $scripts = Join-Path $root 'scripts\localization'
    $runs = @(
        @((Join-Path $root 'tests\localization_tests.py')),
        @((Join-Path $root 'tests\prologue_tests.py')),
        @((Join-Path $root 'tests\prologue_runtime_map_tests.py')),
        @((Join-Path $root 'tests\prologue_pages_tests.py')),
        @((Join-Path $root 'tests\visual_parity_tests.py')),
        @((Join-Path $root 'tests\stage_card_tests.py')),
        @((Join-Path $root 'tests\visual_family_tests.py')),
        @((Join-Path $scripts 'visual_parity.py'), 'check'),
        @((Join-Path $scripts 'prologue_map.py'), 'check'),
        @((Join-Path $scripts 'installation_poems.py'), 'check'),
        @((Join-Path $scripts 'english.py'), 'validate'),
        @((Join-Path $scripts 'ptbr.py'), 'validate'),
        @((Join-Path $scripts 'glyphs.py'), 'check'),
        @((Join-Path $scripts 'review.py'), '--category', 'glyphs', '--strict')
    )
    $prepared = @(Get-PreparedBuilds)
    if ($prepared.Count) { $runs += ,(@((Join-Path $scripts 'odin_text.py'), 'roundtrip') + $prepared) }
    return ,$runs
}

function Get-PreparedBuilds {
    return @(Get-ChildItem -Directory (Join-Path $root 'game\prepared') -ErrorAction SilentlyContinue |
        Where-Object { Test-Path (Join-Path $_.FullName 'eboot.bin') } | ForEach-Object { $_.FullName })
}

function Invoke-LocalizationScripts {
    $python = Get-Python
    foreach ($arguments in $localizationRuns) {
        $name = 'localization-' + [IO.Path]::GetFileNameWithoutExtension($arguments[0])
        if (-not $python) { Add-ValidationSkip $name 'Standard tests' 'failed' 'Python 3 not found (tools\setup.ps1 installs it)'; continue }
        $result = Invoke-TestStep $name $python.Exe (@($python.Args) + @('-I') + $arguments) $root 1800
        if ($result.Status -eq 'passed') { Add-Note (Get-Content -LiteralPath $result.Log -Tail 1 -Encoding UTF8) }
    }
    if (-not @(Get-PreparedBuilds).Count) { Add-Note 'round trip: DATA UNAVAILABLE (no prepared game)' }
}

$titleArtRows = New-Object System.Collections.Generic.List[object]
$titleArtSeconds = 1800

function Get-TitleArtPython {
    $ErrorActionPreference = 'Continue'
    $candidates = @()
    if ($env:OSL_PYTHON) { $candidates += , @{ Exe = $env:OSL_PYTHON; Args = @() } }
    $default = Get-Python
    if ($default) { $candidates += , $default }
    $launcher = Get-Command py -ErrorAction SilentlyContinue
    if ($launcher) { $candidates += , @{ Exe = $launcher.Source; Args = @('-3') } }
    $any = Get-Command python -ErrorAction SilentlyContinue
    if ($any) { $candidates += , @{ Exe = $any.Source; Args = @() } }
    foreach ($candidate in $candidates) {
        $out = @(& $candidate.Exe @($candidate.Args) '-I' '-c' 'import numpy, scipy, PIL, sys; print(sys.executable)' 2>&1)
        if ($LASTEXITCODE -eq 0 -and $out) { return @{ Exe = "$($out[-1])".Trim(); Args = @() } }
    }
    return $null
}

function Read-TitleArtRows([string]$Log) {
    foreach ($line in [IO.File]::ReadAllLines($Log)) {
        if ($line -notmatch '^TITLEART\|') { continue }
        $field = $line.Split('|')
        $titleArtRows.Add([pscustomobject]@{ Build = $field[1]; Subject = $field[2]; Result = $field[3]; Source = $field[4]; Note = $field[5] })
    }
}

# A row that failed fails its step even when the program's exit code does not.
$titleArtJudge = {
    param($log)
    $bad = @([IO.File]::ReadAllLines($log) | Where-Object { $_ -match '^TITLEART\|[^|]*\|[^|]*\|FAIL: ' } | ForEach-Object {
        $field = $_.Split('|')
        "$($field[1]) / $($field[2]): $($field[3].Substring(6).Trim())"
    })
    if ($bad.Count) { return $bad -join '; ' }
}

function Invoke-TitleArt {
    $names = 'title-art-generator', 'title-art-visual-patch', 'title-art', 'title-art-verify'
    $stale = $script:ValidationStale -contains 'osl-tests'
    $python = if ($stale) { $null } else { Get-TitleArtPython }
    if ($stale -or -not $python) {
        $reason = if ($stale) { 'osl-tests did not build (see build.log), so the old program was not run' }
                  else { 'Python 3 with numpy, scipy and Pillow not found; the title art contract cannot be proved (set OSL_PYTHON, or run tools\setup.ps1 -InstallPython)' }
        $first = if ($stale) { 'blocked' } else { 'failed' }
        foreach ($name in $names) {
            Add-ValidationSkip $name 'Standard tests' $first $reason
            $first = 'blocked'
        }
        return
    }
    $manifest = Join-Path $buildDir 'title-art-builds.tsv'
    $isolated = @($python.Args) + @('-I')
    $null = Invoke-TestStep $names[0] $python.Exe ($isolated + (Join-Path $root 'scripts\title_exit\test_title_exit.py')) $root $titleArtSeconds
    $null = Invoke-TestStep $names[1] $python.Exe ($isolated + (Join-Path $root 'tests\visual_patch_tests.py')) $root $titleArtSeconds
    $bin = Join-Path $buildDir 'bin'
    $contract = Invoke-TestStep $names[2] (Join-Path $bin 'osl-tests.exe') @('--title-art', $manifest) $bin $titleArtSeconds @{ Judge = $titleArtJudge }
    Read-TitleArtRows $contract.Log
    if (-not (Test-Path -LiteralPath $manifest)) {
        Add-ValidationSkip $names[3] 'Standard tests' 'failed' 'the title art manifest was not written'
        return
    }
    $arguments = @($python.Args) + @('-W', 'ignore', '-I', (Join-Path $root 'scripts\title_exit\verify_title_art.py'), $manifest, (Join-Path $root 'game\prepared'))
    $verify = Invoke-TestStep $names[3] $python.Exe $arguments $root $titleArtSeconds @{ Judge = $titleArtJudge }
    Read-TitleArtRows $verify.Log
}

function Invoke-BugReportService {
    $name = 'bug-report-service'
    $node = Get-Command node -ErrorAction SilentlyContinue
    if (-not $node) { Add-ValidationSkip $name 'Standard tests' 'skipped' 'Node.js 22 or newer not found'; return }
    Remove-Item Env:\OSL_CPP_REQUEST -ErrorAction SilentlyContinue
    $haveRequest = Test-Path -LiteralPath $requestFile
    $options = @{ Judge = {
        param($log)
        if (-not $haveRequest) { return 'the launcher test did not leave its request (bin\bug-report-request.json), so the contract test did not run' }
        if (-not (Select-String -LiteralPath $log -Pattern '^# skipped 0\s*$' -Quiet)) { return 'a Worker test was skipped; the launcher contract test must run' }
    }.GetNewClosure() }
    if ($haveRequest) { $options.Environment = @{ OSL_CPP_REQUEST = $requestFile } }
    $null = Invoke-TestStep $name $node.Source @('--test', '--test-reporter=tap', 'test/*.test.js') (Join-Path $root 'server\odin-bug-reports') $TimeoutSeconds $options
}

function Invoke-BuildScriptTests {
    if ($script:ValidationStale -contains 'osl-run-probe') {
        Add-ValidationSkip 'build-scripts' 'Standard tests' 'blocked' 'osl-run-probe did not build (see build.log)'
        return
    }
    Invoke-PowerShellScript 'build-scripts' 'tests\build_script_tests.ps1' @((Join-Path $buildDir 'bin\osl-run-probe.exe'))
}

function Invoke-ReleaseHelper {
    $name = 'osl-update-helper-tests-release'
    $helper = Join-Path $root 'build\cmake\clang64-release\trg-updater-clang64\trg-updater.exe'
    if (-not (Test-Path -LiteralPath $helper)) {
        Add-ValidationSkip $name 'Standard tests' 'skipped' 'no release CLANG64 helper (tools\build-updater.ps1 makes it)'
        return
    }
    Invoke-TestExe $name 'osl-update-helper-tests' @() @($helper)
}

$localizationRuns = Get-LocalizationRuns
$steps = @(
    (Step 'Runtime' 'runtime locks and the guest memory table' -Target 'osl-runtime-tests'),
    (Step 'RuntimeStability' 'audio backlog cap: at, below and above the cap, invalid sizes, three formats, reset state, log milliseconds, runtime call site' 'osl-runtime-stability-tests-audio' 'osl-runtime-stability-tests' -Expect @('(?m)^Runtime stability: audio backlog cap: \d+ checks, 0 failures') -Arguments @('--audio')),
    (Step 'RuntimeStability' 'pipeline startup: binaries with the variable absent, empty, 0, 1 and any other value, background unavailable, path without binaries' 'osl-runtime-stability-tests-pipeline' 'osl-runtime-stability-tests' -Expect @('(?m)^Runtime stability: pipeline startup: \d+ checks, 0 failures') -Arguments @('--pipeline')),
    (Step 'RuntimeStability' 'current toolchain: sirit cstdlib, game_install algorithm, presenter cstdlib, CommonDialog initializer' 'osl-runtime-stability-tests-toolchain' 'osl-runtime-stability-tests' -Expect @('(?m)^Runtime stability: current toolchain: \d+ checks, 0 failures') -Arguments @('--toolchain')),
    (Step 'Runtime' 'Windows guest memory (sparse backing, commitment, aliases, release)' -Target 'osl-memory-windows-tests' -Only Windows -Why 'tests the Win32 guest memory code'),
    (Step 'Runtime' 'run log retention and capture in a Windows-subsystem process without standard handles' -Target 'osl-log-tests'),
    (Step 'Runtime' 'validation reports on synthetic suites: numbered runs, summary and log files, failures, progress, interruption' 'validation-report' -Block { Invoke-PowerShellScript 'validation-report' 'tests\validation_tests.ps1' } -Only Windows -Why 'a PowerShell script of the Windows tools'),
    (Step 'Runtime' 'build.ps1 and test.ps1 on a throwaway tree with a simulated game: runs and run logs, exit codes, build failures, arguments' 'build-scripts' 'osl-run-probe' -Block { Invoke-BuildScriptTests } -Only Windows -Why 'a PowerShell script of the Windows tools'),
    (Step 'Runtime' 'tools\test.ps1 -Linux: markers, results, lost and hung runner, plan, the real runner on synthetic steps in UbuntuBuild' 'linux-runner' -Block { Invoke-PowerShellScript 'linux-runner' 'tests\linux_runner_tests.ps1' } -Only Windows -Why 'drives WSL from Windows'),
    (Step 'Runtime' 'tools\_test_linux.sh in UbuntuBuild on synthetic steps: results, Unicode, environment, two jobs, compile and environment failures, interruption' 'linux-runner-wsl' -Block { Invoke-PowerShellScript 'linux-runner-wsl' 'tests\linux_runner_tests.ps1' @('-Wsl') } -Only Windows -Why 'drives WSL from Windows'),
    (Step 'Runtime' 'game file read overlay: replaced ranges, data past the end, size, seek, the host file untouched' -Target 'osl-runtime-overlay-tests' -Expect @('(?m)^runtime file overlay: OK')),
    (Step 'SaveData' 'save folders through the game''s own save and load calls: native and imported saves, attributes and access lists, read-only mounts, failed and partial writes, locked file, interruption, titles and slots' -Target 'osl-savedata-tests' -Expect @('(?m)^save data: OK')),
    (Step 'SaveData' 'launcher Saves page: discovery, save checks, import of files, folders and ZIP archives (PS4, this port, PS Vita), every region into every region, export, backups, restore, failed writes, game-open guard, PS3 refused; real saves through copies' -Target 'osl-save-page-tests' -Expect @('(?m)^saves page: OK', '(?m)^real saves')),
    (Step 'CPU' 'MOVBE, BMI1 and LZCNT emulation and rewrite' -Target 'osl-isa-tests'),
    (Step 'Packages' 'game profile, package identity, build parity of every supported build, layering, settings, keys, controller bindings, controller prompts' -Target 'osl-tests' -Expect @(
        '(?m)^  CUSA05083 1\.00 USA\s+PASS\s*$', '(?m)^  CUSA05083 1\.01 USA\s+PASS\s*$', '(?m)^  CUSA01290 1\.00 Japan\s+PASS\s*$',
        '(?m)^  CUSA01290 1\.02 Japan\s+PASS\s*$', '(?m)^  CUSA05262 1\.00 Europe\s+PASS\s*$', '(?m)^  CUSA05262 1\.01 Europe\s+PASS\s*$',
        '(?m)^  CUSA03873 1\.00 HK\s+PASS\s*$', '(?m)^  CUSA03873 1\.00 Asia\s+PASS\s*$')),
    (Step 'Packages' 'unsupported-build diagnostics: read-only sources, SELF/ELF, feature states, classification, report, prompt and title assets, issue #19, local builds and packages' -Target 'osl-build-diagnostics-tests'),
    (Step 'Packages' 'scripts\game_profiles.py: releases that share a package identity, told apart by eboot.bin' 'game-profiles' -Block { Invoke-ProfileTests } -Command @('python3.12', '-I', '{root}/tests/game_profiles_tests.py')),
    (Step 'Packages' 'patch workflow (cmake script, synthetic files)' 'patch-workflow' -Block { Invoke-PatchWorkflow } -Command @('cmake', '-DOSL_TEST_DIR={build}/patch-workflow-tests', '-P', '{root}/tests/patch_workflow_tests.cmake')),
    (Step 'Packages' 'the AppDir checks of tools\package-linux.sh on synthetic folders' 'appdir-check' -Only Linux -Why 'checks the Linux package' -Command @('bash', '{root}/tools/test-appdir-check.sh')),
    (Step 'Controls' 'controller bindings, persistence, invalid values, reset and shared buttons; Evade on every face, shoulder and trigger button through the game''s own Button Config and conflict check; prompts of both engines after a rebinding, PlayStation and Xbox art, Portuguese (Brazil), every supported build' 'osl-tests-controls' 'osl-tests' -Expect @('(?m)^controls: OK \(', '(?m)^Controller remapping: [1-9]\d* of \d+ builds verified on real files') -Arguments @('--controls')),
    (Step 'Shop' 'Refined shop sales through the game''s own routines on every prepared build: single, bulk, stacks, full counter, last item, Yes and No, consecutive sales, gold and items kept, commands back; the sale log' -Target 'osl-shop-tests' -Expect '(?m)^Shop sale: [1-9]\d* of \d+ builds run on real files'),
    (Step 'Launcher' 'Bug Report: JSON, service address, log choice, privacy filter, report and preview, client against a stand-in transport, My Reports, nothing sent on its own' -Target 'osl-bug-report-tests'),
    (Step 'Launcher' 'Bug Report service (Node, disposable database): submission, receipts, limits, retention, admin, dashboard, and the launcher''s own request' 'bug-report-service' -Block { Invoke-BugReportService } -Only Windows -Why 'needs Node.js, which UbuntuBuild does not have'),
    (Step 'Launcher' 'worker.ps1 (stand-in npx): placeholders, missing files, dry run, failures; nothing deployed' 'worker-script' -Block { Invoke-PowerShellScript 'worker-script' 'tests\worker_script_tests.ps1' } -Only Windows -Why 'a PowerShell script of the Windows tools'),
    (Step 'Launcher' 'launcher window renderer and pacing: Direct3D 11 order and module pins, software fallback, recovery file, startup failure, 60 FPS cap, minimized, VSync, telemetry, existing settings' -Target 'osl-launcher-frame-tests'),
    (Step 'Launcher' 'sidebar page icons and header art' -Target 'osl-launcher-asset-tests'),
    (Step 'Launcher' 'game window size: reported 1920x1080 on 1920x1200, monitors, display scales, real and estimated borders, one proportional reduction, centring' -Target 'osl-window-tests'),
    (Step 'Launcher' 'Portuguese (Brazil) launcher and in-game UI text: table, language switch, composed text, rows for every drawn literal' -Target 'osl-ui-text-tests' -Expect @(
        '(?m)^  source scan: \d+ files \(\+\d+ TRG\), \d+ UI literals, 0 without a row, 0 drawn without Tr', '(?m)^  data tables: 0 without a row')),
    (Step 'Updater' 'versions, release JSON, SHA-256, ZIP safety, staging, protected game and user data, jobs, install, rollback, address policy' -Target 'osl-update-tests'),
    (Step 'Updater' 'loopback HTTP server only: 404, 500, 504, dropped and stalled transfers, cancellation, redirects, address policy, retries, partial files' -Target 'osl-update-network-tests'),
    (Step 'Updater' 'trg-updater.exe end to end on temporary folders: waits for its parent, installs, restarts a marker program, rolls back' -Target 'osl-update-helper-tests' -Only Windows -Why 'trg-updater.exe is the Windows updater'),
    (Step 'Updater' 'the same helper tests against the release CLANG64 helper' 'osl-update-helper-tests-release' -Block { Invoke-ReleaseHelper } -Only Windows -Why 'trg-updater.exe is the Windows updater'),
    (Step 'Features' 'startup notice and frame counter visibility' -Target 'osl-notice-tests'),
    (Step 'Features' 'cursor visibility' -Target 'osl-cursor-tests'),
    (Step 'Features' 'Frame rate pacing: modes, 30 / 60 / 90 / 120 / 144 / 165 / 240 / Unlimited, repeat cadence, VSync and display limits, absolute-slot limiter, one VideoOut path above every renderer, build and language independence' -Target 'osl-frame-pacing-tests'),
    (Step 'Features' 'Frame rate setting for every supported build and language: launcher and video core accept the same modes, default and invalid values are 60, 120 stored and read back, reset, unrelated lines kept' 'osl-tests-frame-rate' 'osl-tests' -Expect @('(?m)^frame rate: OK \(') -Arguments @('--frame-rate')),
    (Step 'Features' 'cheats and Experience Multiplier in the Refined and Classic engines: hooks and live switches on the game''s own instructions (original against cheat), level-up model, session state, F10 menu logic and hotkey, local builds, build x mode x cheat matrix, patch overlap, coexistence, failure paths, diagnostics' -Target 'osl-cheats-tests' -Expect @(
        '(?m)^HK reference: 7 sites, 23 bytes written, 22 changed', '(?m)^Cheat build parity: \d+ build\(s\) verified on real files',
        '(?m)^  Max Gold Gain +BYTE PATCH VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED', '(?m)^  Max Phozon Gain +BYTE PATCH VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED',
        '(?m)^  No AP Consumption +BYTE PATCH VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED', '(?m)^  Infinite PP +BYTE PATCH VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED',
        '(?m)^  Infinite POW +BYTE PATCH VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED', '(?m)^  Infinite Health +HOOK VERIFIED +SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED', '(?m)^  Infinite Arrows +BYTE PATCH VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED',
        '(?m)^  Experience Multiplier +HOOK VERIFIED \(', '(?m)^  Experience Multiplier +LEVEL MODEL VERIFIED \(', '(?m)^Experience build parity: \d+ build\(s\) verified on real files',
        '(?m)^Classic cheat build parity: \d+ build\(s\) verified on real files', '(?m)^  Classic Max Gold Gain +HOOK VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED',
        '(?m)^  Classic Max Phozon Gain +HOOK VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED', '(?m)^  Classic Infinite POW +HOOK VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED',
        '(?m)^  Classic Infinite Health +HOOK VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED', '(?m)^  Classic Infinite Arrows +HOOK VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED',
        '(?m)^  Classic Experience Multiplier +HOOK VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED',
        '(?m)^  Classic Infinite PP +HOOK VERIFIED  SEMANTIC MODEL VERIFIED  LIVE TOGGLE VERIFIED',
        '(?m)^  Classic No AP Consumption +INHERENTLY SATISFIED', '(?m)^Classic coexistence: VERIFIED',
        '(?m)^Cheat matrix \(build x mode x cheat\): \d+ builds x 2 modes x 8 cheats = \d+ cells: \d+ VERIFIED PATCHED on real files, \d+ INHERENTLY SATISFIED, \d+ DATA UNAVAILABLE, 0 UNKNOWN')),
    (Step 'Features' 'local trophies' -Target 'osl-trophy-tests'),
    (Step 'Features' 'Menu & Subtitles: English and Portuguese (Brazil) on every build, saved choice across builds, text containers, control tokens, Portuguese letters, embedded corpus, real archives through the overlay (known fingerprint served, changed one refused, no game file written)' -Target 'osl-text-tests' -Expect @('(?m)^text translation: OK', '(?m)^fingerprint check: ', '(?m)^visual telemetry: \d+ watched',
        '(?m)^Localization visual: PT-BR served prologue asset archive=Odin2_RE_ES\.CPK entry=GUI/REHD_Installation\.mbs',
        '(?m)^Localization visual WARNING: untranslated localized asset archive=Odin2_RE_ES\.CPK entry=Other/HD_M00\.ftx source=ES')),
    (Step 'Features' 'key door prompt (OSL-PKF7C9) through the game''s own routine and C library on every prepared build and language: one or several keys, missing keys, the reported fault reproduced with the old text' -Target 'osl-key-door-tests' -Expect '(?m)^Key door: [1-9]\d* of \d+ builds run on real files'),
    (Step 'Features' 'localized visual telemetry: an entry reported on its first read only, PT-BR hit, replacement miss, untranslated asset, unwatched file silent, session summary' 'osl-runtime-overlay-tests-telemetry' 'osl-runtime-overlay-tests' -Expect @(
        '(?m)^runtime file overlay: OK',
        '(?m)^Localization visual: PT-BR served prologue asset archive=Odin2_RE_ES\.CPK entry=GUI/REHD_Installation\.mbs',
        '(?m)^Localization visual WARNING: PT-BR replacement missed archive=Odin2_RE_ES\.CPK entry=GUI/HD_title\.ftx',
        '(?m)^Localization visual WARNING: untranslated localized asset archive=Odin2_RE_ES\.CPK entry=Other/HD_M00\.ftx source=ES',
        '(?m)^Localization telemetry: visual_hits=3 unique=2 missing=1 untranslated=1')),
    (Step 'Features' 'localization tools: control syntax and checks, English corpus and Japanese map, Portuguese corpus (0 errors), byte-identical round trip of every text container of the prepared games' 'localization-tools' -Block { Invoke-LocalizationScripts } -Count $localizationRuns.Count -Only Windows -Why 'runs on the Windows Python of tools\setup.ps1'),
    (Step 'Features' 'title menu Exit Game: code patch, title layer, its update when the launcher is skipped, failed and interrupted updates, every supported build' 'osl-tests-title-exit' 'osl-tests' -Expect @('(?m)^title exit: OK \(') -Arguments @('--title-exit')),
    (Step 'Features' 'title menu Exit Game art: every supported build and language, Refined and Classic, never INSTALL on an active row; Portuguese (Brazil) SAIR DO JOGO through its visual patch' 'title-art' 'osl-tests' -Block { Invoke-TitleArt } -Count 4 -Only Windows -Why 'needs numpy, scipy and Pillow, which UbuntuBuild does not have'),
    (Step 'Graphics' 'GPU tile layouts and addresses' -Target 'osl-tiling-tests'),
    (Step 'Graphics' 'renderer selection (Auto, Vulkan, OpenGL, Direct3D 11), the Vulkan probe on runtimes 1.0 to 1.4 and without a loader, the window API and the OpenGL requirements' -Target 'osl-renderer-selection-tests'),
    (Step 'Graphics' 'Vulkan buffer arenas without sparse binding: layouts, BDA entries, migration, write after migration, sparse path unchanged (no device)' -Target 'osl-buffer-arena-tests'),
    (Step 'Graphics' 'OpenGL backend (detiler, emitted GLSL through glslang, no context)' -Target 'osl-opengl-backend-tests'),
    (Step 'Graphics' 'OpenGL fast paths (write watch with real faults, state tracker, stream ring, no context)' -Target 'osl-opengl-perf-tests'),
    (Step 'Graphics' 'ANGLE dependency (pin, cache, extraction, DLL staging, package checks, no network)' 'angle-dependency' -Block { Invoke-PowerShellScript 'angle-dependency' 'tests\angle_dependency_tests.ps1' } -Only Windows -Why 'a PowerShell script of the Windows tools')
)

# Features includes the runtime stability steps once.
$wanted = @(if ($Group -contains 'All') { $groupOrder } else { $groupOrder | Where-Object { $Group -contains $_ -or ($_ -eq 'RuntimeStability' -and $Group -contains 'Features') } })
$steps = @($steps | Where-Object { $wanted -contains $_.Group })

foreach ($pattern in $Test) {
    if (-not @($steps | Where-Object { $_.Name -like $pattern }).Count) { Stop-Tool "No test of the chosen groups matches '$pattern' (tools\test.ps1 -List)." }
}
if ($Test.Count) {
    $chosen = @($steps | Where-Object { $name = $_.Name; @($Test | Where-Object { $name -like $_ }).Count })
    # The service test reads the request the launcher test writes.
    if ($chosen.Name -contains 'bug-report-service') { $chosen = @($steps | Where-Object { $chosen -contains $_ -or $_.Name -eq 'osl-bug-report-tests' }) }
    $steps = $chosen
    $wanted = @($wanted | Where-Object { $steps.Group -contains $_ })
}

if ($List) {
    foreach ($name in $wanted) {
        $name
        foreach ($step in @($steps | Where-Object { $_.Group -eq $name })) {
            $where = if ($step.Only) { "$($step.Only) only" } else { 'Windows, Linux' }
            if ($Linux -and $step.Only -eq 'Windows') { continue }
            '  {0,-38}{1,-16}{2}' -f $step.Name, $where, $step.Title
        }
    }
    exit 0
}

$elsewhere = @($steps | Where-Object { $_.Only -and $_.Only -ne $platform })
$steps = @($steps | Where-Object { -not $_.Only -or $_.Only -eq $platform })
if (-not $steps.Count) { Stop-Tool "Nothing to run on ${platform}: $($elsewhere.Name -join ', ') $(if ($Linux) { 'run on Windows only' } else { 'run with -Linux only' })." }
$targets = @($steps | Where-Object { $_.Target } | ForEach-Object { $_.Target } | Select-Object -Unique)

if (-not $Linux) {
    $tc = Resolve-Toolchain 'auto'
    $env:PATH = "$($tc.Bin);$env:PATH"
    if (-not (Test-Path -LiteralPath (Join-Path $buildDir 'build.ninja'))) { Stop-Tool 'Run tools\build.ps1 once first: the tests reuse its build folder.' }
    if ($steps.Name -contains 'osl-bug-report-tests') { Remove-Item -LiteralPath $requestFile -ErrorAction SilentlyContinue }
}

function Get-GroupReport {
    'Odin Sphere Leifthrasir - Test Suite'
    ''
    $counts = @{ PASS = 0; FAIL = 0; SKIPPED = 0; PARTIAL = 0; 'NOT RUN' = 0 }
    foreach ($name in $wanted) {
        $mine = @($steps | Where-Object { $_.Group -eq $name } | ForEach-Object { $_.Results })
        $failed = Get-ValidationCount $mine ($script:ValidationBadStates + 'interrupted')
        $skipped = Get-ValidationCount $mine 'skipped', 'not run'
        $state = if ($failed) { 'FAIL' } elseif (-not $mine.Count) { 'NOT RUN' } elseif ($skipped -eq $mine.Count) { 'SKIPPED' } elseif ($skipped) { 'PARTIAL' } else { 'PASS' }
        $counts[$state]++
        '{0,-18}{1,-9}{2,6:N1} s' -f $name, $state, [double]($mine | ForEach-Object { $_.Seconds } | Measure-Object -Sum).Sum
        if ($notes.ContainsKey($name)) { foreach ($note in $notes[$name]) { "    note: $note" } }
    }
    ''
    if ($titleArtRows.Count) {
        'Title menu Exit Game art (real files = prepared archives read; DATA UNAVAILABLE is never PASS)'
        foreach ($build in @($titleArtRows | ForEach-Object { $_.Build } | Select-Object -Unique)) {
            "  $build"
            foreach ($row in @($titleArtRows | Where-Object { $_.Build -eq $build })) {
                $detail = (@($row.Source, $row.Note) | Where-Object { $_ }) -join '; '
                '    {0,-34}{1,-18}[{2}]' -f $row.Subject, $row.Result, $detail
            }
        }
        ''
    }
    "Groups: $($wanted.Count)"
    "Passed: $($counts.PASS)"
    if ($counts.PARTIAL) { "Passed with skipped steps: $($counts.PARTIAL)" }
    "Failed: $($counts.FAIL)"
    "Skipped: $($counts.SKIPPED)"
    if ($elsewhere.Count) {
        ''
        if ($Linux) { 'Not part of the Linux run (Windows only: tools\test.ps1)' } else { 'Not part of the Windows run (Linux only: tools\test.ps1 -Linux)' }
        foreach ($step in $elsewhere) { "  $($step.Name): $($step.Why)" }
    }
}

function Get-RunHeader {
    "Platform: $(if ($Linux) { 'Linux (WSL UbuntuBuild)' } else { "Windows $([Environment]::OSVersion.Version) (MSYS2 CLANG64)" })"
    'Configuration: RelWithDebInfo'
    "Groups: $($Group -join ', ')"
    if ($Test.Count) { "Tests: $($Test -join ', ')" }
    "Command: tools\test.ps1$(if ($Linux) { ' -Linux' }) -Group $($Group -join ',')$(if ($Test.Count) { " -Test $($Test -join ',')" }) -Jobs $Jobs -TimeoutSeconds $TimeoutSeconds"
}

$running = New-Object System.Collections.Generic.List[object]

function Complete-OneTest {
    $job = Wait-ValidationAny @($running | ForEach-Object { $_.Job })
    $entry = @($running | Where-Object { [object]::ReferenceEquals($_.Job, $job) })[0]
    $null = $running.Remove($entry)
    $result = Wait-ValidationStep $job
    $script:currentGroup = $entry.Step.Group
    Add-LogNotes $result.Log
    $entry.Step.Results = @($result)
}

function Invoke-WindowsSteps {
    if ($targets.Count) {
        if (Invoke-ValidationBlock 'dependencies' 'Build' { $null = Sync-GpuDependencies }) {
            $null = Invoke-ValidationBuild 'build-tests' 'Build' $buildDir $targets
        }
        else {
            Add-ValidationSkip 'build-tests' 'Build' 'blocked' 'the pinned dependencies could not be prepared'
            $script:ValidationStale = @($targets)
        }
    }
    foreach ($step in $steps) {
        while ($running.Count -ge $(if ($step.Block) { 1 } else { $Jobs })) { Complete-OneTest }
        $script:currentGroup = $step.Group
        $first = $script:Validation.Results.Count
        if ($step.Block) { & $step.Block }
        else {
            $job = Start-TestExe $step.Name $step.Target $step.Expect $step.Arguments
            if ($job) { $running.Add(@{ Job = $job; Step = $step }); continue }
        }
        $step.Results = @($script:Validation.Results | Select-Object -Skip $first)
    }
    while ($running.Count) { Complete-OneTest }
}

function Invoke-LinuxSteps([string[]]$BuildSteps) {
    $target = Get-LinuxTarget
    $problem = $target.Problem
    if (-not $problem) {
        try {
            $linuxRoot = ConvertTo-LinuxPath $target.Distro $root
            $environment = @{ NO_COLOR = '1' }
            if ($env:OSL_SAVE_CORPUS) { $environment['OSL_SAVE_CORPUS'] = ConvertTo-LinuxPathList $target.Distro $env:OSL_SAVE_CORPUS }
            $linuxBuild = "$linuxRoot/build/cmake/linux"
            $planned = @(foreach ($step in $steps) {
                $command = if ($step.Target) { @("$linuxBuild/bin/$($step.Target)") + $step.Arguments }
                           else { @($step.Command | ForEach-Object { $_.Replace('{root}', $linuxRoot).Replace('{build}', $linuxBuild) }) }
                @{ Name = $step.Name; Target = $step.Target; Seconds = $TimeoutSeconds; Command = @($command)
                   Directory = $(if ($step.Target) { "$linuxBuild/bin" } else { $linuxRoot })
                   Judge = $(if ($step.Expect.Count) { New-ExpectJudge $step.Expect }) }
            })
            $plan = Join-Path $script:Validation.Directory 'linux-plan.tsv'
            Write-LinuxPlan $plan $environment $planned
            $runner = @('-d', $target.Distro, '--exec', 'bash', "$linuxRoot/tools/_test_linux.sh", (ConvertTo-LinuxPath $target.Distro $plan), "$Jobs")
        } catch { $problem = $_.Exception.Message }
    }
    if ($problem) {
        foreach ($name in $BuildSteps) { Add-ValidationSkip $name 'Build' 'blocked' $problem }
        foreach ($step in $steps) {
            Add-ValidationSkip $step.Name 'Standard tests' 'blocked' $problem
            $step.Results = @($script:Validation.Results[$script:Validation.Results.Count - 1])
        }
        return
    }
    $done = Invoke-LinuxRunner 'wsl.exe' $runner $planned $BuildSteps $target.Distro
    foreach ($step in $steps) {
        $step.Results = @($done[$step.Name])
        $script:currentGroup = $step.Group
        Add-LogNotes $done[$step.Name].Log
    }
}

$total = [int]($steps | Measure-Object -Property Count -Sum).Sum
$stages = @('Standard tests')
$buildSteps = @()
if ($targets.Count) {
    $buildSteps = @($(if ($Linux) { 'linux-environment' } else { 'dependencies' }), 'build-tests')
    $total += 2
    $stages = @('Build') + $stages
}
try {
    $title = if ($Linux) { 'Linux tests (RelWithDebInfo)' } else { 'Tests (RelWithDebInfo)' }
    Start-Validation $title $stages $total $showVerbose -Header @(Get-RunHeader)
    function Stop-Tool([string]$Text) { throw [System.InvalidOperationException]::new($Text) }
    if ($Linux) { Invoke-LinuxSteps $buildSteps } else { Invoke-WindowsSteps }
    foreach ($line in Get-GroupReport) { $script:Validation.Extra.Add($line) }
    exit (Complete-Validation)
}
finally {
    if ($script:Validation -and -not $script:Validation.Closed) { $null = Complete-Validation -Interrupted }
}
