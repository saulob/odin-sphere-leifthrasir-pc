# Automated tests

`tools\test.ps1` runs the headless tests on Windows and, with `-Linux`, in the WSL distribution `UbuntuBuild`. No test
starts the game or the launcher, opens a window or plays audio.

## Requirements

| | Windows | Linux (`-Linux`) |
| --- | --- | --- |
| Before the first run | `tools\setup.ps1`, then `tools\build.ps1` once | the `UbuntuBuild` distribution ([LINUX.md](LINUX.md)) |
| Build folder | `build\cmake\clang64` | `build\cmake\linux`, configured by the run |
| Extra | Python with numpy, scipy and Pillow (`.\tools\setup.ps1 -InstallPython`); Node.js 22 for the Bug Report service | nothing |

Only the test targets are built. The game executable is not built for either platform.

## Commands

```powershell
.\tools\test.ps1                                  # everything, on Windows
.\tools\test.ps1 -Linux                           # everything, in UbuntuBuild
.\tools\test.ps1 -Group SaveData,Controls
.\tools\test.ps1 -Linux -Group SaveData,Controls
.\tools\test.ps1 -List                            # groups, steps and the platforms of each
.\tools\test.ps1 -Test osl-save*                  # steps by name, wildcards, within the chosen groups
.\tools\test.ps1 -Jobs 2                          # test programs side by side (1 to 4; default 1)
.\tools\test.ps1 -TimeoutSeconds 1200             # per test; default 300, with -Linux 900
.\tools\test.ps1 -Verbose                         # also print every log line
.\tools\test.ps1 -Test linux-runner*,validation-report,build-scripts   # the test infrastructure's own tests
```

Groups: `Runtime`, `RuntimeStability`, `SaveData`, `CPU`, `Packages`, `Controls`, `Shop`, `Launcher`, `Updater`,
`Features`, `Graphics`. `-Group Features` also runs `RuntimeStability`.

`-Jobs` applies to test programs only: builds and script steps run alone. Keep the default if memory is short.

`OSL_SAVE_CORPUS` (folders with real saves, separated by `;`) is read on both platforms; with `-Linux` its Windows paths
are converted.

## Platforms

Windows only: the guest memory test, the PowerShell script tests (including the tests of `-Linux` itself), the Windows
update helper, the Bug Report service (Node.js), the localization tools and the title menu art. Linux only:
`appdir-check`. A run names what belongs to the other platform and does not count it.

`tools/build.sh --test` still builds the Linux game and its tests with plain terminal output.

## Results and logs

Every run writes `build\logs\validation\run_NNN\`; `latest\` holds the newest summary and log.

| File | Content |
| --- | --- |
| `summary.txt`, `summary.json` | platform, configuration, groups, command, result of each step, exit codes, failure lines |
| `validation.log` | everything, each line marked with its step |
| `build.log`, `tests.log` | the same by stage |
| `suites\<step>.log` | one step, starting with the command it ran |
| `linux-plan.tsv` | with `-Linux`, the steps and commands sent to the distribution |

Each step ends as `passed`, `failed`, `crashed`, `timeout`, `blocked` (a prerequisite failed), `not run` (a prerequisite
is missing), `skipped` (optional) or `interrupted`. Only `passed` counts as a pass. Builds and data without local game
files are listed as `DATA UNAVAILABLE` notes under their group.

Exit code: `0` everything that ran passed, `1` a failure or an interruption, `2` incomplete.
