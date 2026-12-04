param(
    [Parameter(Mandatory=$true)][string]$BuildDirectory,
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '../../release'),
    [string]$RuntimeInstaller = ''
)
$ErrorActionPreference = 'Stop'
$build = (Resolve-Path -LiteralPath $BuildDirectory).Path
if (-not (Test-Path -LiteralPath (Join-Path $build 'CMakeCache.txt'))) { throw 'Choose a configured native CMake build directory' }
if ($RuntimeInstaller) {
    $installer = (Resolve-Path -LiteralPath $RuntimeInstaller).Path
    $signature = Get-AuthenticodeSignature -LiteralPath $installer
    if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'CN=Microsoft Corporation(?:,|$)') {
        throw 'The runtime installer must have a valid Microsoft Corporation signature'
    }
}
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$destination = (Resolve-Path -LiteralPath $OutputDirectory).Path
& cmake --install $build --config Release --prefix $destination
if ($LASTEXITCODE -ne 0) { throw 'CMake installation failed' }
if ($RuntimeInstaller) { Copy-Item -LiteralPath $installer -Destination (Join-Path $destination 'vc_redist.x64.exe') }
Get-ChildItem -LiteralPath $destination -File | Select-Object Name,Length
