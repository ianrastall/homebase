# Upgrades an installation while its app is open and checks that nothing is lost.
# Both setups have an identity of their own, so an installed Homebase stays as it is. The app itself uses the settings
# and the session folder of Homebase, so this refuses to run while Homebase is open or has work to restore.
# Run inside D:\titania\toolchain\Enter-Toolchain.ps1 after building windows-msvc-release.
param(
    # The installed files of an earlier release. Its version is read from the app.
    [string] $Previous = 'D:\Homebase',
    [string] $Preset = 'windows-msvc-release'
)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'app.ps1')
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build\$Preset"
$test = @{
    AppName        = 'Homebase Upgrade Test'
    AppExe         = $App.AppExe
    AppId          = '0B6F6C0C-5A0E-4C0F-9E0A-6E4F3B1D7A52'
    AppUserModelId = 'Homebase.UpgradeTest'
}
$uninstallKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{$($test.AppId)}_is1"
$shortcut = Join-Path ([Environment]::GetFolderPath('Programs')) "$($test.AppName).lnk"
$sessions = Join-Path $env:LOCALAPPDATA 'Titania\Homebase\sessions'
$settings = 'HKCU:\Software\Titania\Homebase'

if (Get-Process -Name ([IO.Path]::GetFileNameWithoutExtension($App.AppExe)) -ErrorAction SilentlyContinue) { throw 'Close Homebase first.' }
if (Get-ChildItem -LiteralPath $sessions -Directory -ErrorAction SilentlyContinue) { throw "Homebase has work to restore in $sessions." }
if (Test-Path -LiteralPath $uninstallKey) { throw "An earlier run left $($test.AppName) installed." }

$area = (New-Item -ItemType Directory -Path (Join-Path $root ('build\upgrade-check-' + [guid]::NewGuid().ToString('N').Substring(0, 8)))).FullName
$location = Join-Path $area 'Installed'
$application = Join-Path $location $test.AppExe
$running = $null

function Invoke-Setup([string] $Setup, [string] $Log) {
    $process = Start-Process -FilePath $Setup -PassThru -ArgumentList @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/DIR=`"$location`"", "/LOG=`"$(Join-Path $area $Log)`"")
    if (!$process.WaitForExit(180000)) { Stop-Process -Id $process.Id; throw "Timed out: $Setup" }
    if ($process.ExitCode -ne 0) { throw "$Setup exited with $($process.ExitCode). See $area\$Log." }
}

function Start-App {
    $script:running = Start-Process -FilePath $application -PassThru
    Start-Sleep -Seconds 4
    if ($running.HasExited) { throw 'The installed app did not stay open.' }
}

function Confirm-Upgraded([string] $Version) {
    if (!$running.WaitForExit(1000)) { throw 'Setup left the app running.' }
    $script:running = $null
    $installed = (& (Join-Path $location 'ocdb-cli.exe') --version) -join ' '
    if ($installed -notmatch [regex]::Escape($Version)) { throw "Expected $Version after the upgrade, found: $installed" }
    foreach ($file in Get-ChildItem -LiteralPath (Join-Path $build 'bin') -File -Filter '*.exe' | Where-Object { Test-Path -LiteralPath (Join-Path $location $_.Name) }) {
        if ((Get-FileHash $file.FullName).Hash -ne (Get-FileHash (Join-Path $location $file.Name)).Hash) { throw "$($file.Name) was not replaced." }
    }
}

try {
    $versionLine = Select-String -LiteralPath (Join-Path $build 'CMakeCache.txt') -Pattern '^CMAKE_PROJECT_VERSION:STATIC=(.+)$'
    $version = $versionLine.Matches[0].Groups[1].Value
    & (Join-Path $PSScriptRoot 'build.ps1') -Preset $Preset -Identity $test -OutputDir (Join-Path $area 'new')
    $setup = Join-Path $area 'new\HomebaseUpgradeTestSetup.exe'

    $oldVersion = ((& (Join-Path $Previous 'ocdb-cli.exe') --version) -join ' ') -replace '^\D*', ''
    $payload = Join-Path $area 'old'
    Copy-Item -LiteralPath $Previous -Destination $payload -Recurse
    Remove-Item (Join-Path $payload 'unins*')
    $iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    & $iscc /Q "/O$area" "/DAppName=$($test.AppName)" "/DAppExe=$($test.AppExe)" "/DAppId=$($test.AppId)" "/DAppUserModelId=$($test.AppUserModelId)" `
        "/DAppVersion=$oldVersion" "/DPayload=$payload" "/DSetupIcon=$(Join-Path $root 'app\resources\homebase.ico')" '/DOutputBaseFilename=OldSetup' `
        (Join-Path (Get-TitaniaUiRoot $build) 'installer\Titania.iss')
    if ($LASTEXITCODE -ne 0) { throw 'Could not build the earlier setup.' }

    # The Qt SDK must not help the installed app.
    $env:Path = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"
    Remove-Item Env:QT_PLUGIN_PATH, Env:QT_QPA_PLATFORM -ErrorAction SilentlyContinue

    Invoke-Setup (Join-Path $area 'OldSetup.exe') 'old.log'
    Start-App
    $before = (Get-ItemProperty -LiteralPath "$settings\databases" -ErrorAction SilentlyContinue).recent -join '|'
    Invoke-Setup $setup 'upgrade.log'
    Confirm-Upgraded $version
    Write-Output "Upgraded $oldVersion to $version while the app was open."

    # Work of an earlier session, restored in the app, has to be offered again after Setup closes it.
    $pgn = Join-Path $area 'games.pgn'
    Set-Content -LiteralPath $pgn -Value "[White `"A`"]`n`n1. e4 e5 1-0`n`n[White `"B`"]`n`n1. d4 *`n"
    $planted = (New-Item -ItemType Directory -Force -Path (Join-Path $sessions 'session-upgrade')).FullName
    & (Join-Path $location 'ocdb-cli.exe') import $pgn (Join-Path $planted 'batch-0.ocdb') 2>$null
    Start-App
    Add-Type -AssemblyName UIAutomationClient, UIAutomationTypes
    $named = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, 'Restore Work')
    $restore = [Windows.Automation.AutomationElement]::RootElement.FindFirst('Descendants', $named)
    if (!$restore) { throw 'The app did not offer the work of the earlier session.' }
    $restore.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    Start-Sleep -Seconds 2
    Invoke-Setup $setup 'reinstall.log'
    Confirm-Upgraded $version
    if (!(Test-Path -LiteralPath (Join-Path $planted 'batch-0.ocdb\moves.dat'))) { throw 'The upgrade lost the Clipbase of the open app.' }
    Start-App
    if (![Windows.Automation.AutomationElement]::RootElement.FindFirst('Descendants', $named)) { throw 'The work was not offered after the upgrade.' }
    Stop-Process -Id $running.Id -Force
    $running.WaitForExit()
    $running = $null
    Write-Output 'Setup closed the app with unsaved work, and the new version offers it again.'

    if (((Get-ItemProperty -LiteralPath "$settings\databases" -ErrorAction SilentlyContinue).recent -join '|') -ne $before) { throw 'The settings changed.' }
    $uninstall = Start-Process -FilePath (Join-Path $location 'unins000.exe') -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -PassThru
    [void] $uninstall.WaitForExit(60000)
    Start-Sleep -Seconds 2
    if ((Test-Path -LiteralPath $application) -or (Test-Path -LiteralPath $shortcut)) { throw 'The uninstaller left the app or its shortcut.' }
    if (!(Test-Path -LiteralPath (Join-Path $planted 'batch-0.ocdb\moves.dat'))) { throw 'The uninstaller deleted user data.' }
    Write-Output 'Uninstalling removed the app and kept settings and data.'
} finally {
    if ($running -and !$running.HasExited) { Stop-Process -Id $running.Id -Force; $running.WaitForExit() }
    $uninstaller = Join-Path $location 'unins000.exe'
    if (Test-Path -LiteralPath $uninstaller) { Start-Process -FilePath $uninstaller -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -Wait }
    # None existed before this test.
    Get-ChildItem -LiteralPath $sessions -Directory -Filter 'session-*' -ErrorAction SilentlyContinue | Remove-Item -Recurse -Force
    Remove-Item -LiteralPath $area -Recurse -Force -ErrorAction SilentlyContinue
}
