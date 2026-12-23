[Русский](README.md) · **English**

# StreamFix

When you share your entire screen in Discord with FxSound enabled, viewers may hear the game twice or hear their own voices echo back. StreamFix removes the extra copy from the stream. You still hear everything through FxSound, including voice chat.

**[Download StreamFix.exe for Windows x64](https://github.com/speedyticket/fxsound-discord-streamfix/releases/latest/download/StreamFix.exe)**

- Runs from a single EXE in the system tray.
- Lets you share audio from new apps without configuring each one.
- Reapplies the fix when Discord or FxSound restarts.

## Getting started

The EXE is **unsigned**. To verify it, run `Get-FileHash .\StreamFix.exe -Algorithm SHA256` in PowerShell and compare the result with [StreamFix.exe.sha256](https://github.com/speedyticket/fxsound-discord-streamfix/releases/latest/download/StreamFix.exe.sha256).

1. Open FxSound and Discord, then run StreamFix without admin rights. It briefly restarts FxSound, so start it before your call.
2. Click the waveform icon in the tray. Check for **Active** and the right Discord client.
3. Share your **entire screen** with sound on.

![StreamFix tray menu showing Active for Discord Phoenix](docs/tray-menu.png)

Select **Start with Windows** to run at sign-in. If both clients are open, choose one in the tray. StreamFix defaults to Phoenix.

## Why the echo happens

Discord can exclude its own audio and still capture your friends’ voices. FxSound plays a second, slightly delayed mix of everything you hear. That mix includes both the game and the call.

StreamFix starts FxSound as a child of Discord’s media process. When Discord asks Windows to [exclude its process tree from audio capture](https://learn.microsoft.com/en-us/windows/win32/api/audioclientactivationparams/ns-audioclientactivationparams-audioclient_process_loopback_params), the processed mix drops out too. The original app audio stays in the stream.

StreamFix doesn’t capture or process audio, install drivers or inject DLLs. A second process can restore FxSound if the tray app crashes. Use **Exit** instead of killing both processes.

## Compatibility

Tested on Windows 11 x64 (build 26300) with FxSound 1.2.16.0.

- **Phoenix 2.0.101652** — a viewer confirmed the fix during a live share.
- **Classic 1.0.9274** — tested with local loopback capture only, without a viewer.

Discord updates can change how capture works. If the fix stops working, check **Diagnostics**. Choose **Disable** before closing FxSound yourself, or StreamFix may restart it.

## Idle performance

Both processes averaged **0.024% of one logical CPU**, **4.18 MiB** of private memory and a **23.66 MiB** combined working set. The 65-second test used a build from before the final recovery changes.

## Uninstall

Uncheck **Start with Windows**, select **Exit**, wait for FxSound to resume and delete the EXE. You can also remove the logs in `%LOCALAPPDATA%\StreamFix` and settings in `HKCU\Software\StreamFix`.

## Build

Run `.\release.cmd` with Visual Studio 2022 or newer, MSVC x64 and the Windows SDK installed. The EXE and checksum go to `dist\`. Run `.\tests\lab.ps1` in PowerShell 7 for isolated recovery tests.

[MIT](LICENSE) · [Changelog](CHANGELOG.md) · Independent project, unaffiliated with Discord or FxSound.
