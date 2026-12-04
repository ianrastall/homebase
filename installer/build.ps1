param(
    [string] $QtRoot = $env:Qt6_ROOT,
    [string] $RedistRoot = $env:VCToolsRedistDir,
    [string] $Iscc,
    [string] $Lgpl3Text
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$release = Join-Path $root 'build\windows-msvc-release'
$outputDir = New-Item -ItemType Directory -Force -Path (Join-Path $root 'build\installer')
$stage = New-Item -ItemType Directory -Path (Join-Path $outputDir.FullName ('stage-' + [Guid]::NewGuid().ToString('N')))

function Invoke-Checked([string] $Executable, [string[]] $Arguments) {
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Executable exited with code $LASTEXITCODE." }
}

try {
    if (!$Iscc) {
        $Iscc = @(
            (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
            "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
            "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
        ) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } | Select-Object -First 1
    }
    if (!$Iscc) { throw 'Inno Setup 6 is required to create HomebaseSetup.exe.' }
    if (!$QtRoot -or !$RedistRoot) { throw 'Set Qt6_ROOT and VCToolsRedistDir in the build environment.' }

    $qtBin = Join-Path $QtRoot 'bin'
    $env:Path = "$qtBin;$env:Path"
    $crt = @(Get-ChildItem -LiteralPath (Join-Path $RedistRoot 'x64') -Directory -Filter 'Microsoft.VC*.CRT')
    if ($crt.Count -ne 1) { throw 'Expected one x64 Microsoft VC CRT directory in VCToolsRedistDir.' }

    $executables = @(
        (Join-Path $release 'app\OpenChessDb.exe')
        (Join-Path $release 'app\qtadvanceddocking-qt6.dll')
        (Join-Path $release 'cli\ocdb-cli.exe')
    )
    Copy-Item -LiteralPath $executables -Destination $stage.FullName
    Get-ChildItem -LiteralPath $crt[0].FullName -File -Filter '*.dll' | Copy-Item -Destination $stage.FullName

    $versionLine = Invoke-Checked (Join-Path $stage.FullName 'ocdb-cli.exe') @('--version')
    if ($versionLine -notmatch '^ocdb-cli (\d+\.\d+\.\d+)$') { throw 'Cannot read the release version.' }
    $version = $Matches[1]
    Invoke-Checked (Join-Path $qtBin 'windeployqt.exe') @(
        '--release', '--no-translations', '--no-compiler-runtime', '--no-opengl-sw',
        '--no-system-d3d-compiler', '--no-system-dxc-compiler',
        '--skip-plugin-types', 'generic,networkinformation,tls',
        (Join-Path $stage.FullName 'OpenChessDb.exe')
    )

    $notices = New-Item -ItemType Directory -Path (Join-Path $stage.FullName 'licenses')
    Copy-Item -LiteralPath (Join-Path $root 'LICENSE'), (Join-Path $root 'THIRD_PARTY.md'),
        (Join-Path $root 'core\third_party\chess-library.LICENSE') -Destination $notices.FullName
    Copy-Item -LiteralPath (Join-Path $release '_deps\qtads-src\LICENSE') -Destination (Join-Path $notices.FullName 'Qt-ADS-LGPL-2.1.txt')
    $qtLicense = Join-Path $notices.FullName 'LGPL-3.0.txt'
    if ($Lgpl3Text) {
        Copy-Item -LiteralPath $Lgpl3Text -Destination $qtLicense
    } else {
        Invoke-WebRequest -Uri 'https://raw.githubusercontent.com/spdx/license-list-data/main/text/LGPL-3.0-only.txt' -OutFile $qtLicense
    }

    Invoke-Checked $Iscc @(
        "/O$($outputDir.FullName)", "/DHomebaseVersion=$version", "/DPayload=$($stage.FullName)",
        (Join-Path $PSScriptRoot 'Homebase.iss')
    )
} finally {
    # The staging directory is unique to this run and resolved under the build output.
    $resolvedStage = (Resolve-Path -LiteralPath $stage.FullName).Path
    $outputPrefix = $outputDir.FullName.TrimEnd('\') + '\'
    if ($resolvedStage.StartsWith($outputPrefix, [StringComparison]::OrdinalIgnoreCase)) {
        Remove-Item -LiteralPath $resolvedStage -Recurse -Force
    }
}
