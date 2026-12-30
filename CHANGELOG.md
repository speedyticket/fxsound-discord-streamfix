# Changelog

## [1.0.1](https://github.com/speedyticket/fxsound-discord-streamfix/releases/tag/v1.0.1)

- Fix duplicate audio and voice echo when Discord Phoenix runs audio in a separate `discord_media.exe` process.
- Skip Discord processes that exit during detection so a restart can proceed without a retry delay.

## [1.0.0](https://github.com/speedyticket/fxsound-discord-streamfix/releases/tag/v1.0.0)

First public release for Windows x64.

- Detect Discord Phoenix and Classic and select one client for full-screen audio sharing.
- Keep local playback on FxSound while excluding the processed copy from compatible Discord streams.
- Provide tray controls, optional startup at sign-in and local diagnostics.
- Monitor process exits, restore normal playback on disable or exit, and require a ready recovery helper before restarting FxSound.
