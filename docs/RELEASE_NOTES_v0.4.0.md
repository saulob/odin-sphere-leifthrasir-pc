# Odin Sphere Leifthrasir PC v0.4.0

Odin Sphere Leifthrasir for PlayStation 4 as a native PC port for Windows and, experimentally, Linux and Steam Deck

**No game files are included.** You need your own legally obtained Odin Sphere Leifthrasir PS4 package from one of the supported builds

This release adds a Saves page to the launcher, extends controller remapping and fixes the problems reported since v0.3.0

## New Features

### Saves page

The launcher has a new **Saves** page that works with the saves of every supported region

- **Import PS4 save**: a decrypted PS4 save or a save from this port, taken from the save file, a ZIP archive or a folder
- **PS Vita saves**: a decrypted PS Vita save is imported the same way, when it passes the same checks. Refined progress from a PS Vita save has not been verified in the game
- **Create backup**, **restore** and **Import backup**: dated copies are kept in `user\save_backups` and are never deleted on their own
- **Export PS4 save**: a copy of your save to a folder you choose
- **Between regions**: a save from one region can be imported into another

Before a save is replaced it is backed up, and the new file is checked before it takes the old one's place

One save file holds both the Refined and the Classic slots, so these actions move all of them together. Encrypted console saves must be decrypted first, and an exported save is not signed or encrypted for a console

## Controller Improvements

- **Evade on the face buttons** (Refined): the game only offered L1, R1, L2 and R2. You can now choose A, B, X or Y (Cross, Circle, Square, Triangle) in the game's **System > Button Config**. For Evade on B (Circle), first give Skill, which uses Circle by default, another button
- **Button prompts follow your Controller bindings**: menus, the HUD, tutorial lines and skill command labels show the button that now does the action, in Xbox or PlayStation style
- The launcher also warns when a touchpad click you assign to one button would press the Touchpad button too

## Bug Fixes

- **Saves that could not be overwritten**: a save file the system refused to write, such as a read-only or hidden file copied from a PS Vita or another PC, made every save fail. The game now writes a new file and replaces the old one only when it is complete, and a failed save no longer blocks later saves and loads in the same session
- **Exit Game** on the title menu switched between Classic and Refined instead of closing the game, after an update with **Show this launcher** turned off
- **Windowed mode** opened smaller than the chosen size, for example 1520 x 855 instead of 1920 x 1080 on a 1920 x 1200 monitor. All window sizes are now listed, and one that does not fit the monitor is reduced just enough to fit
- **Portuguese (Brazil) crash when using keys on a door** that asks for more than one key, on the European version

## Launcher and Updater Improvements

- **High CPU use and a slow launcher** are fixed: on Windows the launcher now draws with Direct3D 11, falls back to software drawing when that fails, draws at most 60 frames a second and none while minimized
- If the launcher cannot open at all, try `odin_sphere_leifthrasir.exe --launcher --launcher-renderer software`
- **Windows "error 740" when updating**: the update helper now tells Windows that it needs no administrator rights, which addresses the likely cause. This takes effect for updates made **from** v0.4.0 on, see [Installation and Updating](#installation-and-updating)
- A failed update is now explained in the launcher, with what to do, and the update helper's log is added to the next log
- The updater checks that the game folder can be written before it downloads

## Stability and Diagnostics

- **Shop, "Sell in Bulk" freeze**: the cause is not known yet and this release does **not** fix it. The log now records what happens at the shop, so if it happens to you, please send that log from the launcher's **Bug Report** page
- A save that cannot be written is recorded in the log
- The log also records how the launcher is drawing, its frame timing and how the game window was sized

## Known Limitations

- The bulk sale freeze in the shop is not fixed
- **PS3 and RPCS3 saves cannot be imported.** No PS3 save of this game has been available to work out its format
- A save that is damaged or invalid cannot be backed up or replaced from the Saves page. Move its file out of the save folder, then restore or import
- If the game cannot write a save, it may show no message. Check the log if progress is missing
- In Spanish on the original European version (1.00), the game's own message for missing keys on a door is faulty and can crash the game. Portuguese (Brazil) is fixed, and the game's Spanish text is left as it is. Updating to European 1.01 or using another language avoids it
- Button prompts:
  - Keyboard keys are never shown
  - Bindings are read when the game starts, and one set applies to every controller
  - Paddles and extra buttons have no picture, and some prompts have none for L3 and R3; those keep the PlayStation button's
  - Some Refined skill command pictures do not follow the game's **Button Config**
- Evade on the face buttons is Refined only. Classic has no Evade
- **USA 1.01, Hong Kong and Asia** could not be checked on real game files. Evade on the face buttons, the rebound button prompts and other fixes that depend on the game's code or files are unconfirmed there
- **Linux and Steam Deck remain experimental** and have not been tested on real Linux PCs or a Steam Deck

## Downloads

| File | Platform | Size |
| --- | --- | --- |
| `OdinSphereLeifthrasirPC-v0.4.0-windows-x64.zip` | Windows 10 and 11, 64-bit | 34.8 MB (36,447,691 bytes) |
| `OdinSphereLeifthrasirPC-v0.4.0-x86_64.AppImage` | Linux x86-64 and Steam Deck, glibc 2.31 or later | 30.1 MB (31,516,992 bytes) |

SHA-256 checksums:

```
6f7357908b1be3669a0828e83d33d8644e09b9c4a7ec9d16988abc5692a9ad0e  OdinSphereLeifthrasirPC-v0.4.0-windows-x64.zip
6c0adb600a1288c949ac5a4a3a0c43d6802ad1734e4513c0fe39a9f43c7a6001  OdinSphereLeifthrasirPC-v0.4.0-x86_64.AppImage
```

The matching `.sha256` files are attached to the release, and the updater uses them to verify what it downloads

## Installation and Updating

### Supported game versions

| Region | Title ID | Versions |
| --- | --- | --- |
| USA | `CUSA05083` | 1.00 and 1.01 |
| Japan | `CUSA01290` | 1.00 and 1.02 |
| Europe | `CUSA05262` | 1.00 and 1.01 |
| Hong Kong | `CUSA03873` | 1.00 |
| Asia (Korean archives) | `CUSA03873` | 1.00 |

### New installation

- **Windows**: extract `OdinSphereLeifthrasirPC-v0.4.0-windows-x64.zip` into a folder you can write to (not `Program Files`), run **odin_sphere_leifthrasir.exe**, then use **Install game...** with your own `.pkg`
- **Linux / Steam Deck**: make `OdinSphereLeifthrasirPC-v0.4.0-x86_64.AppImage` executable, put it in a folder you can write to and run it

### Updating from an earlier version

Use **UPDATE NOW** in the launcher. Your installed game (`game`), your saves, settings and trophies (`user`) and your logs are not touched

**If the update stops with "Could not start the program (740)"**, update by hand once. The older version you are updating from runs its own update helper, so it can still hit this error

1. Close the game and the launcher
2. Extract the v0.4.0 ZIP to a temporary folder
3. Copy everything inside its `OdinSphereLeifthrasirPC-v0.4.0-windows-x64` folder over your current game folder, replacing the files
4. Start **odin_sphere_leifthrasir.exe**

The ZIP holds no `game`, `user` or `logs` folder, so copying over your old folder keeps your installed game, saves and settings. Do not delete the old folder first. If you want an extra safety copy, copy the `user` folder somewhere else

On Linux, replace the old AppImage with the new one in the same folder

### Windows SmartScreen

The program is not digitally signed, so Windows may warn the first time it starts. If you downloaded it from this project's GitHub releases page, choose **More info**, then **Run anyway**

## Security Verification

You can check the downloads yourself with these VirusTotal reports. VirusTotal is an additional check, not a guarantee of safety

| File | SHA-256 | VirusTotal |
| --- | --- | --- |
| `OdinSphereLeifthrasirPC-v0.4.0-windows-x64.zip` | `6f7357908b1be3669a0828e83d33d8644e09b9c4a7ec9d16988abc5692a9ad0e` | [VirusTotal report](https://www.virustotal.com/gui/file/6f7357908b1be3669a0828e83d33d8644e09b9c4a7ec9d16988abc5692a9ad0e) |
| `OdinSphereLeifthrasirPC-v0.4.0-x86_64.AppImage` | `6c0adb600a1288c949ac5a4a3a0c43d6802ad1734e4513c0fe39a9f43c7a6001` | [VirusTotal report](https://www.virustotal.com/gui/file/6c0adb600a1288c949ac5a4a3a0c43d6802ad1734e4513c0fe39a9f43c7a6001) |
