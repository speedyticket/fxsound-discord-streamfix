# StreamFix

**Clean streams. Unchanged sound.**

[Download StreamFix.exe](https://github.com/speedyticket/fxsound-discord-streamfix/releases/latest/download/StreamFix.exe) · [Release notes and SHA-256](https://github.com/speedyticket/fxsound-discord-streamfix/releases/latest) · [Русский](README.ru.md)

When you share your entire screen with sound in Discord, viewers may hear each app twice and hear their own voices coming back through the stream. StreamFix keeps FxSound processing your local audio, including voice chat, while Discord shares the original app audio.

One portable Windows x64 executable. No installer, extra virtual audio device or per-app routing. New apps follow Discord’s normal full-screen capture rules.

## Quick start

1. Save **StreamFix.exe** in a folder where you can leave it. The executable is **unsigned**. To verify the download, compare the output of `Get-FileHash .\StreamFix.exe -Algorithm SHA256` in PowerShell with the checksum on the release page.
2. Start FxSound and Discord as usual. Run StreamFix as the same Windows user without elevation. Applying the fix briefly restarts FxSound, so do this before a call.
3. Open the waveform icon in the notification area. Check for **Active** and the intended Discord client. If the icon is hidden, open the tray overflow.
4. Share your **entire screen** with sound enabled. Ask a viewer to check for duplicate audio and voice echo. **Active** confirms process placement. Only a listener can confirm the transmitted mix.

To run automatically at sign-in, select **Start with Windows** in the tray menu. It is off by default. Turn it off before moving the EXE, then turn it back on from the new location.

## Tray menu

| Item | What it does |
| --- | --- |
| StreamFix, status and client | Shows the version, current state and selected Discord client. |
| Enable / Disable | Applies the fix or returns FxSound to normal operation. |
| Use Phoenix / Use Classic | Appears when both clients are running. Phoenix is the initial preference. Only one client can be protected at a time. |
| Start with Windows | Toggles startup for the current Windows user. |
| Diagnostics | Shows process IDs and versions, with the option to open the local log. |
| Exit | Restores normal FxSound operation and closes StreamFix. |

## How it works

FxSound reads audio from its virtual playback device, processes the mix and plays it on your physical device. A full-screen capture that excludes Discord can still pick up FxSound’s output. This adds a delayed copy of application audio and brings other participants’ voices back into the stream.

StreamFix identifies the Discord media process and checks the executable signatures and login context. It starts the installed FxSound executable with that process as its parent using the [Windows process creation API](https://learn.microsoft.com/en-us/windows/win32/api/processthreadsapi/nf-processthreadsapi-updateprocthreadattribute). When Discord excludes its own [process tree from loopback capture](https://learn.microsoft.com/en-us/windows/win32/api/audioclientactivationparams/ns-audioclientactivationparams-audioclient_process_loopback_params), Windows also excludes the processed copy.

StreamFix is not an equalizer. It never captures or processes audio, changes audio device settings, installs drivers, injects DLLs or modifies either application. It has no telemetry. A second instance of the same EXE waits for the controller to disconnect so it can restore FxSound after a crash.

## Compatibility and limits

| Environment | Evidence |
| --- | --- |
| Windows 11 x64, build 26300 · FxSound 1.2.16.0 · Discord Phoenix 2.0.101652 | A listener confirmed the fix in a real full-screen share. |
| Discord Classic 1.0.9274 | Local loopback tests verified the filtering mechanism. A viewer has yet to confirm the live stream. |

- Other versions may work. Changes to Discord’s capture method, process layout or child-process policy can interfere. A future client update may require a StreamFix update.
- Applying, switching or removing the fix can briefly interrupt playback. Disable StreamFix before intentionally closing FxSound. Otherwise it may restart FxSound.
- StreamFix watches for process exits and checks for new clients periodically. If an attachment fails, it limits retries. Check **Diagnostics**, resolve the cause and toggle **Disable** then **Enable**.
- If both StreamFix processes are forcibly terminated, automatic recovery cannot be guaranteed. Start FxSound normally if needed.

**Measured idle use.** Across both processes on the test PC, a 65-second sample of the original working build averaged 0.024% of one logical CPU, 4.18 MiB of private committed memory and 23.66 MiB of combined working set. These measurements predate the final recovery changes. The two memory figures overlap.

## Disable or uninstall

For temporary use, select **Disable**. To remove StreamFix, uncheck **Start with Windows**, select **Exit**, wait for FxSound to resume and delete the EXE. Optional leftovers are the local logs in `%LOCALAPPDATA%\StreamFix` and preferences in `HKEY_CURRENT_USER\Software\StreamFix`.

## Build and test

Install Visual Studio 2022 or newer with **Desktop development with C++**, the x64 MSVC toolset and a Windows SDK. From the repository root in PowerShell, run the following command.

```powershell
.\release.cmd
```

The build produces `dist\StreamFix.exe` and `dist\StreamFix.exe.sha256`. The C++ runtime is linked statically.

Run `.\tests\lab.ps1` in a non-elevated PowerShell 7 desktop session to exercise process recovery with isolated test executables. The lab substitutes fixture names, paths and identity checks in a generated test copy. It does not exercise production signature verification or measure Discord audio. GitHub Actions builds the x64 EXE, checks its checksum and compiles the fixtures.

[MIT License](LICENSE) · [Changelog](CHANGELOG.md)

StreamFix is an independent project with no affiliation with or endorsement from Discord or FxSound.
