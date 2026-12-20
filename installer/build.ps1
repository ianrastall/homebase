# Builds HomebaseSetup.exe in the project root and keeps a copy in build\installer from the Release preset.
# Run inside D:\titania\toolchain\Enter-Toolchain.ps1 after building windows-msvc-release.
# test-upgrade.ps1 builds a copy with another identity into another folder.
param([string] $Preset = 'windows-msvc-release', [hashtable] $Identity, [string] $OutputDir)

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'app.ps1')
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build\$Preset"
if ($Identity) { $App = $Identity }
if (!$OutputDir) { $OutputDir = Join-Path $root 'build\installer' }
$output = New-Item -ItemType Directory -Force -Path $OutputDir

# The ADS license file is also named LICENSE, so it ships under a distinct name.
$adsLicense = Join-Path $output.FullName 'Qt-ADS-LGPL-2.1.txt'
Copy-Item -LiteralPath (Join-Path $build '_deps\qtads-src\LICENSE') -Destination $adsLicense
$fathomLicense = Join-Path $output.FullName 'Fathom-MIT.txt'
Copy-Item -LiteralPath (Join-Path $root 'core\third_party\fathom\LICENSE') -Destination $fathomLicense
# The shared installer omits TLS plugins by default. HTTPS uses Windows Schannel.
$tls = New-Item -ItemType Directory -Force -Path (Join-Path $build 'bin\tls')
Copy-Item -LiteralPath (Join-Path $env:Qt6_ROOT 'plugins\tls\qschannelbackend.dll') -Destination $tls.FullName -Force
$stockfishNotices = @(& (Join-Path $PSScriptRoot 'stockfish.ps1') -BuildDir $build -Cache (Join-Path $root 'build\stockfish-19'))
$fastchessNotices = @(& (Join-Path $PSScriptRoot 'fastchess.ps1') -BuildDir $build -Cache (Join-Path $root 'build\fastchess-1.8.3'))

& (Join-Path (Get-TitaniaUiRoot $build) 'tools\Build-TitaniaInstaller.ps1') @App `
    -BuildDir $build `
    -Files @('OpenChessDb.exe', 'qtadvanceddocking-qt6.dll', 'ocdb-cli.exe', 'player-names.bin', 'stockfish.exe', 'fastchess.exe',
        'tls\qschannelbackend.dll') `
    -SetupIcon (Join-Path $root 'app\resources\homebase.ico') `
    -OutputDir $output.FullName `
    -PreferredDir 'D:\Homebase' `
    -Notices (@((Join-Path $root 'LICENSE'), (Join-Path $root 'THIRD_PARTY.md'),
        (Join-Path $root 'core\third_party\chess-library.LICENSE'), (Join-Path $root 'app\resources\merida\GPL-2.0.txt'),
        (Join-Path $root 'data\player-names.tar.gz'), (Join-Path $root 'data\build_player_names.py'), $adsLicense, $fathomLicense) + $stockfishNotices + $fastchessNotices)

if (!$Identity) { Copy-Item -LiteralPath (Join-Path $output.FullName 'HomebaseSetup.exe') -Destination (Join-Path $root 'HomebaseSetup.exe') -Force }
