# Stage the pinned official fastchess Windows x64 distribution for Homebase.
param([Parameter(Mandatory)] [string] $BuildDir, [Parameter(Mandatory)] [string] $Cache)

$ErrorActionPreference = 'Stop'
$directory = (New-Item -ItemType Directory -Path $Cache -Force).FullName
$archiveName = 'fastchess-windows-x86-64.zip'
$archive = Join-Path $directory $archiveName
$sha256 = 'E4C66CCEEC4122D0638022DA55E6841487A1DD9A4819685893749DBD7C645033'
if (!(Test-Path -LiteralPath $archive -PathType Leaf) -or (Get-FileHash -LiteralPath $archive).Hash -ne $sha256) {
    $partial = "$archive.part"
    $uri = "https://github.com/Disservin/fastchess/releases/download/v1.8.3-alpha/$archiveName"
    & curl.exe --fail --location --retry 2 --silent --show-error $uri --output $partial
    if ($LASTEXITCODE -ne 0) { throw "Could not download $uri." }
    if ((Get-FileHash -LiteralPath $partial).Hash -ne $sha256) { throw "Unexpected SHA-256 for $uri." }
    Move-Item -LiteralPath $partial -Destination $archive -Force
}
Expand-Archive -LiteralPath $archive -DestinationPath $directory -Force
$source = Join-Path $directory 'fastchess-windows-x86-64'
Copy-Item -LiteralPath (Join-Path $source 'fastchess.exe') -Destination (Join-Path $BuildDir 'bin\fastchess.exe') -Force
$license = Join-Path $directory 'Fastchess-MIT.txt'
$distribution = Join-Path $directory 'Fastchess-1.8.3-upstream.zip'
Copy-Item -LiteralPath (Join-Path $source 'LICENSE') -Destination $license -Force
Copy-Item -LiteralPath $archive -Destination $distribution -Force
$license
$distribution
