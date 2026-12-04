# Builds build\installer\HomebaseSetup.exe from the Release preset.
# Run inside D:\titania\toolchain\Enter-Toolchain.ps1 after building windows-msvc-release.
param([string] $Preset = 'windows-msvc-release')

$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'app.ps1')
$root = Split-Path -Parent $PSScriptRoot
$build = Join-Path $root "build\$Preset"
$output = New-Item -ItemType Directory -Force -Path (Join-Path $root 'build\installer')

# The ADS license file is also named LICENSE, so it ships under a distinct name.
$adsLicense = Join-Path $output.FullName 'Qt-ADS-LGPL-2.1.txt'
Copy-Item -LiteralPath (Join-Path $build '_deps\qtads-src\LICENSE') -Destination $adsLicense

& (Join-Path (Get-TitaniaUiRoot $build) 'tools\Build-TitaniaInstaller.ps1') @App `
    -BuildDir $build `
    -Files @('OpenChessDb.exe', 'qtadvanceddocking-qt6.dll', 'ocdb-cli.exe') `
    -SetupIcon (Join-Path $root 'app\resources\homebase.ico') `
    -OutputDir $output.FullName `
    -PreferredDir 'D:\Homebase' `
    -Notices @((Join-Path $root 'LICENSE'), (Join-Path $root 'THIRD_PARTY.md'),
        (Join-Path $root 'core\third_party\chess-library.LICENSE'), $adsLicense)
