# Lab binaries have distinct names, mutex, settings and log. No production files are patched.
$ErrorActionPreference='Stop'
Set-Location (Split-Path $PSScriptRoot)
$lab=(New-Item -ItemType Directory -Force .\build\lab).FullName
$cpp=Get-Content .\src\StreamFix.cpp -Raw -Encoding utf8
$cpp=$cpp.Replace('L"FxSound.exe"','L"SFTestAudio.exe"').Replace('L"Discord.exe"','L"SFTestPhoenix.exe"').Replace('L"discord_media.exe"','L"SFTestMedia.exe"')
$cpp=$cpp.Replace('!helper && _wcsicmp(e.szExeFile,','!helper && _wcsicmp(e.szExeFile,L"SFTestClassic.exe") && _wcsicmp(e.szExeFile,')
$cpp=$cpp.Replace('!_wcsicmp(base.c_str(),L"SFTestPhoenix.exe")','!_wcsicmp(base.c_str(),L"SFTestPhoenix.exe") || !_wcsicmp(base.c_str(),L"SFTestClassic.exe")')
$cpp=$cpp.Replace('bool ph=loaded','bool ph=helper || loaded')
$cpp=$cpp.Replace('L"discord_media_core.dll"','L"SFTestPhoenix.exe"').Replace('L"discord_voice.node"','L"SFTestClassic.exe"')
$cpp=$cpp.Replace('StreamFix.Controller.1','StreamFix.Lab.Mutex').Replace('StreamFix.Tray.1','StreamFix.Lab.Tray')
$cpp=$cpp.Replace('L"Software\\StreamFix"','L"Software\\StreamFixLab"').Replace('L"\\StreamFix"','L"\\StreamFixLab"')
$cpp=$cpp.Replace('L"StreamFix",RRF_RT_REG_SZ','L"StreamFixLab",RRF_RT_REG_SZ').Replace('runKey,L"StreamFix"','runKey,L"StreamFixLab"')
$cpp=$cpp.Replace('Software\\Microsoft\\Windows\\CurrentVersion\\Run','Software\\StreamFixLab\\Startup')
if ($cpp.Contains('CurrentVersion\\Run')) {throw 'Test startup not isolated'}
$cpp=$cpp.Replace('if (startNormally(path.c_str()))','if (false)')
$cpp=$cpp.Replace('if (!SetEvent(ready.get()))', 'if (GetEnvironmentVariableW(L"SF_LAB_REJECT_READY",nullptr,0)) return 3; if (!SetEvent(ready.get()))')
$start=$cpp.IndexOf('require(!versionOf(path).empty()')
$end=$cpp.IndexOf('return lock;', $start)
if ($start -lt 0 -or $end -lt $start) {throw 'verify fixture mismatch'}
$cpp=$cpp.Substring(0,$start)+'require(directory(path)==directory(executable),"Fixture outside lab");'+$cpp.Substring($end)
if($cpp.Contains('L"FxSound.exe"') -or $cpp.Contains('L"Discord.exe"')) {throw 'Bad fixture names'}
Set-Content "$lab\Lab.cpp" $cpp -Encoding utf8
& .\tests\compile.cmd
if ($LASTEXITCODE) {throw 'Lab build failed'}
if ($args -contains '-CompileOnly') {return}
function Start-Fixture([string]$name,[string]$mode='') {
    $params=@{FilePath="$lab\$name.exe"; WindowStyle='Hidden'; PassThru=$true}
    if($mode){$params.ArgumentList=$mode}
    Start-Process @params
}
function Find-Fixtures([string]$name) {
    Get-Process -Name $name -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq "$lab\$name.exe" }
}
function Get-AudioState {
    $found=@(Find-Fixtures SFTestAudio)
    if($found.Count -eq 1){return "$($found[0].Id)/$($found[0].Parent.Id)"}
    return "count=$($found.Count)"
}
function Wait-Audio([string]$pattern,[string]$scenario,[int]$seconds=24) {
    $deadline=(Get-Date).AddSeconds($seconds)
    do {
        $state=Get-AudioState
        if ($state -match $pattern) {
            Start-Sleep -Milliseconds 1650
            if ((Get-AudioState) -eq $state) {Write-Host "PASS $scenario $state"; return}
        }
        Start-Sleep -Milliseconds 250
    } while((Get-Date) -lt $deadline)
    throw "$scenario failed. Expected $pattern. Found $state"
}
function Send-TestMenu([int]$id) {
    & "$lab\fixture.exe" command StreamFix.Lab.Tray $id
    if($LASTEXITCODE){throw 'Menu command failed'}
}
$fixtures='SFTestTray','SFTestPhoenix','SFTestMedia','SFTestClassic','SFTestAudio'
foreach($name in $fixtures) {if (Find-Fixtures $name) {throw 'Previous test still running'}}
try {
    $host1=Start-Fixture SFTestPhoenix job
    $audio=Start-Fixture SFTestAudio
    Start-Sleep -Milliseconds 300
    if($host1.HasExited) {throw "Cannot create Job $($host1.ExitCode)"}
    $env:SF_LAB_REJECT_READY='1'
    try { $unready=Start-Fixture SFTestTray } finally { Remove-Item Env:\SF_LAB_REJECT_READY }
    Start-Sleep -Seconds 3
    if ($audio.HasExited -or $unready.HasExited -or @(Find-Fixtures SFTestTray).Count -ne 1) {
        throw 'Controller changed playback without a ready helper'
    }
    Send-TestMenu 104
    if (!$unready.WaitForExit(5000)) {throw 'Failed to close unready test'}
    Write-Host 'PASS helper not ready, original audio preserved'
    $tray=Start-Fixture SFTestTray
    $media=Find-Fixtures SFTestMedia
    if ($media.Parent.Id -ne $host1.Id) {throw 'Missing Phoenix media child'}
    Wait-Audio "/$($host1.Id)$" 'split Phoenix attaches to main process'
    $attached=Get-AudioState
    $media.Kill()
    if (!$media.WaitForExit(3000)) {throw 'Media did not exit'}
    Start-Sleep -Milliseconds 500
    $replacement=Find-Fixtures SFTestMedia
    if ($replacement.Parent.Id -ne $host1.Id) {throw 'Missing replacement media child'}
    Send-TestMenu 105
    Wait-Audio "^$attached$" 'media restart preserves audio PID' 5
    $second=Start-Fixture SFTestTray
    if (!$second.WaitForExit(3000) -or $second.ExitCode) {throw 'Duplicate instance'}
    Write-Host 'PASS duplicate'
    $startup='HKCU:\Software\StreamFixLab\Startup'
    Send-TestMenu 102
    Start-Sleep -Milliseconds 400
    if ((Get-ItemPropertyValue $startup StreamFixLab) -ne ('"'+$tray.Path+'"')) {throw 'startup entry'}
    Send-TestMenu 102
    Start-Sleep -Milliseconds 400
    if ((Get-Item $startup).GetValue('StreamFixLab')) {throw 'startup removal'}
    Write-Host 'PASS startup on/off (isolated key)'
    $audio=Find-Fixtures SFTestAudio
    $host1.Kill()
    if (!$audio.WaitForExit(2000)) {throw 'Job failed to terminate child'}
    Wait-Audio "/$($tray.Id)$" 'media crash with kill-on-close Job'
    $host2=Start-Fixture SFTestPhoenix media
    Wait-Audio "/$($host2.Id)$" 'replacement PID'
    $audio=Find-Fixtures SFTestAudio
    $audio.Kill()
    Wait-Audio "/$($host2.Id)$" 'audio crash'
    Send-TestMenu 101
    Wait-Audio "/$($tray.Id)$" 'disable'
    New-Item "$lab\fail.once" -ItemType File -Force | Out-Null
    Send-TestMenu 101
    Wait-Audio "/$($tray.Id)$" 'failed launch fallback'
    $afterFailure=Find-Fixtures SFTestAudio
    Start-Sleep -Seconds 7
    if ($afterFailure.HasExited) {throw 'failed launch loop'}
    if (Test-Path "$lab\fail.once") {throw 'failure not triggered'}
    Send-TestMenu 101
    Start-Sleep -Seconds 1
    Send-TestMenu 101
    Wait-Audio "/$($host2.Id)$" 'enable'
    $audio=Find-Fixtures SFTestAudio
    $guard=Find-Fixtures SFTestTray | Where-Object Id -ne $tray.Id
    $guard.Kill()
    Start-Sleep -Milliseconds 1800
    if (@(Find-Fixtures SFTestTray).Count -ne 2 -or $audio.HasExited) {throw 'Guard replacement failed'}
    Write-Host 'PASS guard restart without audio restart'
    $host2.Kill()
    Wait-Audio "/$($tray.Id)$" 'media crash, child survived'
    $classic=Start-Fixture SFTestClassic media
    Send-TestMenu 105
    Wait-Audio "/$($classic.Id)$" 'classic'
    $phoenix=Start-Fixture SFTestPhoenix media
    Start-Sleep -Milliseconds 400
    Send-TestMenu 105
    Wait-Audio "/$($phoenix.Id)$" 'simultaneous clients'
    Send-TestMenu 106
    Wait-Audio "/$($classic.Id)$" 'switch to classic'
    Send-TestMenu 104
    if (!$tray.WaitForExit(10000)) {throw 'exit timeout'}
    if (@(Find-Fixtures SFTestAudio).Count -ne 1) {throw 'missing ordinary playback'}
    Write-Host 'PASS exit'
    $tray=Start-Fixture SFTestTray
    Wait-Audio "/$($classic.Id)$" 'relaunch'
    $grouped=Find-Fixtures SFTestAudio
    $tray.Kill()
    if (!$grouped.WaitForExit(8000)) {throw 'Helper did not restore after controller crash'}
    Start-Sleep -Seconds 3
    if (@(Find-Fixtures SFTestAudio).Count -ne 1 -or (Find-Fixtures SFTestTray)) {
        throw 'Recovery did not leave exactly one audio process'
    }
    Write-Host 'PASS controller crash'
} finally {
    Get-Content "$env:LOCALAPPDATA\StreamFixLab\StreamFix.log" -Tail 5 -ErrorAction SilentlyContinue
    foreach($name in $fixtures){
        Find-Fixtures $name | ForEach-Object {if(!$_.HasExited){$_.Kill()}}
    }
}
