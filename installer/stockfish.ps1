# Stage the official x64 Stockfish release and its corresponding source for the installer.
param([Parameter(Mandatory)] [string] $BuildDir, [Parameter(Mandatory)] [string] $Cache)

$ErrorActionPreference = 'Stop'

function Get-VerifiedStockfishFile([string] $Uri, [string] $Path, [string] $Sha256) {
    if ((Test-Path -LiteralPath $Path -PathType Leaf) -and (Get-FileHash -LiteralPath $Path).Hash -eq $Sha256) { return }
    $partial = "$Path.part"
    & curl.exe --fail --location --retry 2 --silent --show-error $Uri --output $partial
    if ($LASTEXITCODE -ne 0) { throw "Could not download $Uri." }
    if ((Get-FileHash -LiteralPath $partial).Hash -ne $Sha256) { throw "Unexpected SHA-256 for $Uri." }
    Move-Item -LiteralPath $partial -Destination $Path -Force
}

$directory = (New-Item -ItemType Directory -Path $Cache -Force).FullName
$archiveName = 'stockfish-windows-x86-64-universal.zip'
$archive = Join-Path $directory $archiveName
Get-VerifiedStockfishFile "https://github.com/official-stockfish/Stockfish/releases/download/sf_19/$archiveName" $archive `
    '3C8BF1F9EA66A09350A40DF4F632288285AC206D99F33AB5842C408FC30B48A7'
Expand-Archive -LiteralPath $archive -DestinationPath $directory -Force
$source = Join-Path $directory 'stockfish'
$binary = Join-Path $source 'stockfish-windows-x86-64-universal.exe'
$networkName = 'nn-1a298aa575a0.nnue'
Get-VerifiedStockfishFile "https://tests.stockfishchess.org/api/nn/$networkName" (Join-Path $source "src\$networkName") `
    '1A298AA575A085434D29027978DC36867FE9C5BCEA9376654B7A8EBA1E52DFC2'
Copy-Item -LiteralPath $binary -Destination (Join-Path $BuildDir 'bin\stockfish.exe') -Force
$license = Join-Path $directory 'Stockfish-GPL-3.0.txt'
Copy-Item -LiteralPath (Join-Path $source 'Copying.txt') -Destination $license -Force
$sourceArchive = Join-Path $directory 'Stockfish-19-source.zip'
$sourceFiles = @('src', 'scripts', 'AUTHORS', 'Copying.txt', 'README.md', 'Top CPU Contributors.txt') | ForEach-Object { Join-Path $source $_ }
Compress-Archive -LiteralPath $sourceFiles -DestinationPath $sourceArchive -CompressionLevel Fastest -Force
$license
$sourceArchive
