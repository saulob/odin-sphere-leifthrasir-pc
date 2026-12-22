# First boot

The project builds and the installed USA 1.00 and 1.01, Japanese 1.00 and 1.02, European 1.00 and 1.01, Hong Kong 1.00 and Asia 1.00 games are recognized and prepared.
These checks run without a window and without executing game code:

```powershell
.\tools\build.ps1
.\tools\test.ps1
build\cmake\clang64\bin\odin_sphere_leifthrasir.exe --check-game game\prepared\CUSA05083-1.00 build\image\CUSA05083-1.00 | Out-Host
build\cmake\clang64\bin\odin_sphere_leifthrasir.exe build\image\CUSA05083-1.00\boot.bin --app0 game\prepared\CUSA05083-1.00 --cpu-only --check-imports | Out-Host
build\cmake\clang64\bin\odin_sphere_leifthrasir.exe --check-game game\prepared\CUSA01290-1.02 build\image\CUSA01290-1.02 | Out-Host
build\cmake\clang64\bin\odin_sphere_leifthrasir.exe build\image\CUSA01290-1.02\boot.bin --app0 game\prepared\CUSA01290-1.02 --cpu-only --check-imports | Out-Host
build\cmake\clang64\bin\odin_sphere_leifthrasir.exe --check-game game\prepared\CUSA05262-1.01 build\image\CUSA05262-1.01 | Out-Host
build\cmake\clang64\bin\odin_sphere_leifthrasir.exe build\image\CUSA05262-1.01\boot.bin --app0 game\prepared\CUSA05262-1.01 --cpu-only --check-imports | Out-Host
```

`--check-imports` prints `Imports: 0 missing` for each supported build: every PS4 import of the
eboot and its bundled modules is either provided by the game's own modules or implemented by the
runtime. `--check-game` runs the same readiness check the launcher's Play page uses and prints the
active build label. The program has no console window: `| Out-Host` makes PowerShell wait for it and show its output.

## The first manual run

From the repository, after `tools\build.ps1` has completed:

```powershell
.\tools\build.ps1 -Run
```

`-Run` sets the MSYS2 `PATH`, starts `odin_sphere_leifthrasir.exe`, and waits until it exits. The terminal stays concise: the complete run log is written to `build\logs`, its path is printed when the program ends (also when only the launcher was opened), and `.\tools\build.ps1 -Run -VerboseRuntime` also mirrors it to the terminal. The launcher
opens; the Play page should already say **Ready to play** for the active build. With both releases
installed, the active build is the newest prepared one; the status names its region and version, for
example **Ready to play · CUSA05083 1.00 USA**, **CUSA01290 1.02 Japan**, **CUSA05262 1.01 Europe**, **CUSA03873 1.00 HK** or **CUSA03873 1.00 Asia**, and the
line below gives the finished package's metadata (`APP_VER 1.00 · VERSION 1.01` for the USA build). Press **PLAY**. The
runtime, graphics, audio, controller and UI behavior is tested manually only.

The first manual pass should also check the new parity features: Display's Aspect Ratio and Window
size choices, Graphics' Render resolution (try 720p, then 1440p, then 4K), the Gameplay readouts and
(on any build) the **Menu & Subtitles** language and the game's own Voice Language choice
(in the in-game Options), the Trophies page, and the Controls page's keyboard bindings. Keep Render
resolution at Native while checking the rest first.

To return the diagnostics, attach the newest log:

```
build\logs\odin_sphere_leifthrasir_NNN.log
```

Detailed logging is on by default. If it is turned off in About → Diagnostics, a normal exit removes that
run's log; crashes and abnormal exits still keep it, and so does every `build.ps1 -Run` (`--keep-log`). The About page's **Open logs folder** button opens the
active log folder (or creates the default logs folder when no log exists yet).

(The release layout uses `logs\odin_sphere_leifthrasir_NNN.log` next to `odin_sphere_leifthrasir.exe`.)

## Reading the log

The boot path reports these stages in order:

| Line | Meaning |
| --- | --- |
| `OSL: game build CUSA05083 1.00 USA` or `CUSA01290 1.02 Japan` | the boot image matches the supported executable |
| `GPU: window and <Vulkan, OpenGL or Direct3D 11> presenter ready; ... HLE symbols` | the video core created its window, device and presenter |
| `Mapped N bytes, ... applied N relocations` | the guest image was mapped and imports were written |
| `Starting linked module ...` / `Module ... initializer returned 0` | `libc.prx` and `libSceFios2.prx` initialized |
| `Entering original x86-64 code at guest offset ...` | the first guest instruction is about to run |
| `STOP: first unsupported PS4 import: ...` | the guest reached an import the runtime does not implement; the caller return offset is printed |
| `CRASH REPORT` | a fatal fault: the exception, the faulting module or guest offset, registers, the stack top and the frame chain, up to the closing rule |
| `Hang diagnostic written: logs\hang_NNN.txt (...)` | Windows: the game window stopped answering or no frame was presented; the file holds every thread's stack and the game keeps running |

If the process stops at an import or a fault, the log identifies the first broken stage. Do not
patch a later failure before that stage is understood.
