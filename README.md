**Русский** · [English](README.en.md)

# StreamFix

При демонстрации всего экрана в Discord с включённым FxSound зрители могут слышать игру дважды и собственные голоса с задержкой. StreamFix убирает эхо из трансляции. Вы по-прежнему слышите игру и разговор через FxSound.

**[Скачать StreamFix.exe для Windows x64](https://github.com/speedyticket/fxsound-discord-streamfix/releases/latest/download/StreamFix.exe)**

![Меню StreamFix в трее с активным исправлением для Phoenix](docs/tray-menu.png)

- Работает в трее без установки.
- Не требует настраивать звук для каждого нового приложения.
- Автоматически восстанавливает работу после перезапуска Discord или FxSound.

## Как запустить

У EXE **нет цифровой подписи**. Для проверки выполните в PowerShell `Get-FileHash .\StreamFix.exe -Algorithm SHA256` и сравните результат с суммой в [StreamFix.exe.sha256](https://github.com/speedyticket/fxsound-discord-streamfix/releases/latest/download/StreamFix.exe.sha256).

1. Откройте FxSound и Discord, затем запустите StreamFix без прав администратора. Лучше сделать это до звонка — FxSound ненадолго перезапустится.
2. Нажмите на значок звуковой волны в трее. В меню должны появиться статус **Active** и название клиента Discord.
3. Включите демонстрацию **всего экрана** со звуком.

Для автозапуска отметьте **Start with Windows**. Если открыты оба клиента, в меню можно выбрать один из них. По умолчанию выбран Phoenix.

## Откуда берётся эхо

FxSound воспроизводит обработанную смесь звуков игры и звонка с небольшой задержкой. Этот поток может попасть в трансляцию, даже если Discord исключил из неё собственный звук.

StreamFix запускает FxSound как дочерний процесс Discord. Если Phoenix выносит звук в отдельный `discord_media.exe`, StreamFix запускает FxSound на одном уровне с ним. Когда Discord просит Windows [исключить своё дерево процессов из захвата](https://learn.microsoft.com/en-us/windows/win32/api/audioclientactivationparams/ns-audioclientactivationparams-audioclient_process_loopback_params), обработанная копия тоже исключается. В трансляции остаётся исходный звук приложений.

StreamFix не обрабатывает аудио, не устанавливает драйверы и не внедряет DLL. Если программа в трее даст сбой, второй процесс поможет восстановить звук. Для выхода нажмите **Exit**. Если завершить оба процесса вручную, восстановление может не сработать.

## Совместимость

Проверено на Windows 11 x64 (сборка 26300) с FxSound 1.2.16.0.

- **Phoenix 2.0.101652** — зритель подтвердил, что повторы и эхо исчезли.
- **Phoenix 2.0.102170** — нужен StreamFix 1.0.1 или новее. Зритель подтвердил, что эхо исчезло. Звук приложения проверили локально.
- **Classic 1.0.9274** — захват проверили локально, без зрителя.

После обновления Discord способ захвата может измениться. Если эхо вернулось, загляните в **Diagnostics**. Чтобы закрыть FxSound вручную, сначала выберите **Disable**, иначе StreamFix может запустить его снова.

## Удаление

Снимите флажок **Start with Windows**, нажмите **Exit** и дождитесь запуска FxSound. Удалите EXE. Журналы останутся в `%LOCALAPPDATA%\StreamFix`, настройки — в `HKCU\Software\StreamFix`.

## Сборка

Нужны Visual Studio 2022 или новее, MSVC x64 и Windows SDK. Запустите `.\release.cmd` из корня проекта. EXE и контрольная сумма появятся в `dist\`. Для проверки восстановления запустите `.\tests\lab.ps1` в PowerShell 7.

[MIT](LICENSE) · [История изменений](CHANGELOG.md) · Независимый проект, не связанный с Discord и FxSound.
