param(
    [string]$BuildDirectory = '',
    [string]$StageDirectory = '',
    [string]$OutputDirectory = (Join-Path $PSScriptRoot '../../dist-installer'),
    [string]$Version = '',
    [string]$RuntimeInstaller = '',
    [switch]$DownloadVCRedist,
    [string]$OutputBaseName = 'Launchdeck-Setup-Windows-x64',
    [string]$IsccPath = ''
)

$ErrorActionPreference = 'Stop'
$repoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '../..')).Path
$nativeRoot = Join-Path $repoRoot 'native'
$issScript = Join-Path $nativeRoot 'installer\launchdeck.iss'

if (-not (Test-Path -LiteralPath $issScript)) {
    throw "Installer script not found: $issScript"
}

function Find-Iscc {
    param([string]$ExplicitPath)
    if ($ExplicitPath) {
        if (-not (Test-Path -LiteralPath $ExplicitPath)) { throw "Specified ISCC.exe not found: $ExplicitPath" }
        return (Resolve-Path -LiteralPath $ExplicitPath).Path
    }
    $cmd = Get-Command iscc -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $candidates = @(
        (Join-Path $env:LOCALAPPDATA 'Programs\Inno Setup 6\ISCC.exe'),
        'C:\Program Files (x86)\Inno Setup 6\ISCC.exe',
        'C:\Program Files\Inno Setup 6\ISCC.exe',
        (Join-Path $env:USERPROFILE 'tools\inno-setup-6\ISCC.exe')
    )
    if ($env:INNO_SETUP_DIR) {
        $candidates = @((Join-Path $env:INNO_SETUP_DIR 'ISCC.exe')) + $candidates
    }
    foreach ($candidate in $candidates) {
        if ($candidate -and (Test-Path -LiteralPath $candidate)) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }
    throw @"
Inno Setup 6 compiler (ISCC.exe) was not found.
Install it once with:
  winget install --id JRSoftware.InnoSetup --scope user
Or pass -IsccPath 'C:\path\to\ISCC.exe'.
"@
}

function Resolve-Version {
    param([string]$InputVersion)
    $raw = $InputVersion.Trim()
    if (-not $raw) {
        $cmakeText = Get-Content -LiteralPath (Join-Path $nativeRoot 'CMakeLists.txt') -Raw
        if ($cmakeText -match 'set\s*\(\s*LAUNCHER_APP_VERSION\s+"([vV]?[0-9]+\.[0-9]+\.[0-9]+)"') {
            $raw = $Matches[1]
        } elseif ($cmakeText -match 'project\s*\(\s*ProjectLauncher\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)') {
            $raw = $Matches[1]
        } else {
            $raw = '1.5.1'
        }
    }
    if ($raw.StartsWith('v') -or $raw.StartsWith('V')) {
        $raw = $raw.Substring(1)
    }
    $numeric = '1.5.1.0'
    if ($raw -match '^([0-9]+)\.([0-9]+)\.([0-9]+)(?:\.([0-9]+))?') {
        $rev = if ($Matches[4]) { $Matches[4] } else { '0' }
        $numeric = "$($Matches[1]).$($Matches[2]).$($Matches[3]).$rev"
    }
    return @{ Display = $raw; Numeric = $numeric }
}

$iscc = Find-Iscc -ExplicitPath $IsccPath
$ver = Resolve-Version -InputVersion $Version

New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null
$resolvedOutput = (Resolve-Path -LiteralPath $OutputDirectory).Path

$tempDir = ''
try {
    $resolvedStage = ''
    if ($StageDirectory) {
        $resolvedStage = (Resolve-Path -LiteralPath $StageDirectory).Path
    } else {
        if (-not $BuildDirectory) {
            foreach ($guess in @((Join-Path $repoRoot '.audit\native-build'), (Join-Path $nativeRoot 'build-release'))) {
                if (Test-Path -LiteralPath (Join-Path $guess 'CMakeCache.txt')) {
                    $BuildDirectory = $guess
                    break
                }
            }
        }
        if (-not $BuildDirectory) {
            throw 'Pass -BuildDirectory (configured Release CMake build dir) or -StageDirectory.'
        }

        $tempDir = Join-Path ([System.IO.Path]::GetTempPath()) ("launchdeck-stage-" + [System.Guid]::NewGuid().ToString('N').Substring(0, 8))
        New-Item -ItemType Directory -Path $tempDir -Force | Out-Null
        $stagePath = Join-Path $tempDir 'files'

        $redistPath = $RuntimeInstaller
        if (-not $redistPath -and $DownloadVCRedist) {
            $redistPath = Join-Path $tempDir 'vc_redist.x64.exe'
            Write-Host '[installer] Downloading Microsoft Visual C++ x64 Redistributable...'
            Invoke-WebRequest -Uri 'https://aka.ms/vs/17/release/vc_redist.x64.exe' -OutFile $redistPath
        }

        $pkgArgs = @{
            BuildDirectory = $BuildDirectory
            OutputDirectory = $stagePath
        }
        if ($redistPath) { $pkgArgs.RuntimeInstaller = $redistPath }
        & (Join-Path $PSScriptRoot 'package.ps1') @pkgArgs | Out-Null
        if ($LASTEXITCODE -ne 0) { throw 'Packaging step failed' }
        $resolvedStage = (Resolve-Path -LiteralPath $stagePath).Path
    }

    foreach ($req in @('ProjectLauncher.exe', 'slint_cpp.dll', 'README.md')) {
        if (-not (Test-Path -LiteralPath (Join-Path $resolvedStage $req))) {
            throw "Required staged file missing: $req (in $resolvedStage)"
        }
    }

    $includeRedist = if (Test-Path -LiteralPath (Join-Path $resolvedStage 'vc_redist.x64.exe')) { '1' } else { '0' }
    Write-Host "[installer] Building $OutputBaseName.exe (version $($ver.Display), vc_redist=$includeRedist) with $iscc"

    & $iscc `
        "/DAppVersion=$($ver.Display)" `
        "/DAppNumericVersion=$($ver.Numeric)" `
        "/DSourceDir=$resolvedStage" `
        "/DOutputDir=$resolvedOutput" `
        "/DOutputBaseName=$OutputBaseName" `
        "/DIncludeVCRedist=$includeRedist" `
        $issScript
    if ($LASTEXITCODE -ne 0) { throw "ISCC failed with exit code $LASTEXITCODE" }

    $setupExe = Join-Path $resolvedOutput "$OutputBaseName.exe"
    if (-not (Test-Path -LiteralPath $setupExe)) {
        throw "Expected installer output not found: $setupExe"
    }
    $hash = (Get-FileHash -LiteralPath $setupExe -Algorithm SHA256).Hash
    $sizeMb = [math]::Round((Get-Item -LiteralPath $setupExe).Length / 1MB, 2)
    Write-Host "[installer] Created $setupExe ($sizeMb MB)"
    Write-Host "[installer] SHA256: $hash"
} finally {
    if ($tempDir -and (Test-Path -LiteralPath $tempDir)) {
        Remove-Item -LiteralPath $tempDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}
