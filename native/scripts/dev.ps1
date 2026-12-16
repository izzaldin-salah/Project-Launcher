param(
    [switch]$Watch,
    [switch]$NoLaunch,
    [switch]$Clean,
    [string]$BuildDirectory = ""
)

$ErrorActionPreference = 'Stop'

$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$nativeDir = Join-Path $repoRoot 'native'
if (-not $BuildDirectory) {
    $BuildDirectory = Join-Path $repoRoot '.audit\native-build-dev'
}

# Prepend common local toolchain paths when present (keeps PATH portable on other PCs)
$extraPaths = @(
    'C:\Program Files\CMake\bin',
    "$env:USERPROFILE\tools\cmake-3.31.5-windows-x86_64\bin",
    "$env:USERPROFILE\tools\ninja",
    'C:\msys64\ucrt64\bin'
) | Where-Object { Test-Path $_ }
if ($extraPaths.Count -gt 0) {
    $env:PATH = ($extraPaths -join ';') + ';' + $env:PATH
}

function Find-SlintDir {
    if ($env:Slint_DIR -and (Test-Path $env:Slint_DIR)) { return $env:Slint_DIR }
    $candidates = @(
        "$env:USERPROFILE\tools\slint\lib\cmake\Slint",
        'C:\slint\lib\cmake\Slint'
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return $c }
    }
    return ''
}

function Stop-DevApp {
    param([string]$ExePath)
    $normTarget = [System.IO.Path]::GetFullPath($ExePath)
    Get-Process -Name 'ProjectLauncher' -ErrorAction SilentlyContinue | ForEach-Object {
        try {
            if ($_.Path -and ([System.IO.Path]::GetFullPath($_.Path) -ieq $normTarget)) {
                Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue
            }
        } catch {}
    }
}

function Ensure-Configured {
    if ($Clean -and (Test-Path $BuildDirectory)) {
        Write-Host "[dev] Cleaning $BuildDirectory..." -ForegroundColor DarkGray
        Remove-Item -Recurse -Force $BuildDirectory
    }
    if (Test-Path (Join-Path $BuildDirectory 'CMakeCache.txt')) { return }

    Write-Host "[dev] Configuring fast Debug dev build in $BuildDirectory..." -ForegroundColor Cyan
    $cmakeArgs = @(
        '-S', $nativeDir,
        '-B', $BuildDirectory,
        '-G', 'Ninja',
        '-DCMAKE_BUILD_TYPE=Debug',
        '-DBUILD_TESTING=OFF',
        '-DLAUNCHER_DEV_FAST_UI=ON',
        '-DCMAKE_CXX_FLAGS_DEBUG=-O0 -g0'
    )
    if (Test-Path 'C:\msys64\ucrt64\bin\g++.exe') {
        $cmakeArgs += '-DCMAKE_CXX_COMPILER=C:/msys64/ucrt64/bin/g++.exe'
    }
    $slintDir = Find-SlintDir
    if ($slintDir) {
        $cmakeArgs += "-DSlint_DIR=$slintDir"
    }

    & cmake @cmakeArgs
    if ($LASTEXITCODE -ne 0) { throw "CMake configure failed (exit $LASTEXITCODE)." }
}

function Invoke-DevBuild {
    param([bool]$LaunchApp)
    $exePath = Join-Path $BuildDirectory 'ProjectLauncher.exe'
    $jobs = [Math]::Max(2, [int]$env:NUMBER_OF_PROCESSORS)

    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    if (Test-Path $exePath) {
        Stop-DevApp -ExePath $exePath
    }

    & cmake --build $BuildDirectory --target ProjectLauncher --parallel $jobs
    $sw.Stop()
    if ($LASTEXITCODE -ne 0) {
        Write-Host ("[dev] Build failed after {0:N1}s" -f $sw.Elapsed.TotalSeconds) -ForegroundColor Red
        return $false
    }

    Write-Host ("[dev] Built ProjectLauncher.exe in {0:N1}s" -f $sw.Elapsed.TotalSeconds) -ForegroundColor Green
    if ($LaunchApp -and (Test-Path $exePath)) {
        Start-Process -FilePath $exePath -WorkingDirectory $BuildDirectory | Out-Null
        Write-Host "[dev] Launched dev instance." -ForegroundColor Cyan
    }
    return $true
}

Ensure-Configured
$ok = Invoke-DevBuild -LaunchApp (-not $NoLaunch)
if (-not $Watch) {
    if (-not $ok) { exit 1 }
    exit 0
}

Write-Host "[dev] Watching native\ui and native\src for changes (Ctrl+C to stop)..." -ForegroundColor Yellow

$watchDirs = @(
    (Join-Path $nativeDir 'ui'),
    (Join-Path $nativeDir 'src')
)
$extensions = @('.slint', '.cpp', '.hpp', '.h', '.svg', '.ttf')

function Get-SourceStamp {
    $latest = [datetime]::MinValue
    $latestFile = ''
    foreach ($dir in $watchDirs) {
        if (-not (Test-Path $dir)) { continue }
        Get-ChildItem -Path $dir -Recurse -File -ErrorAction SilentlyContinue | ForEach-Object {
            if ($extensions -contains $_.Extension.ToLowerInvariant()) {
                if ($_.LastWriteTimeUtc -gt $latest) {
                    $latest = $_.LastWriteTimeUtc
                    $latestFile = $_.FullName
                }
            }
        }
    }
    return @{ Time = $latest; File = $latestFile }
}

$last = Get-SourceStamp
try {
    while ($true) {
        Start-Sleep -Milliseconds 350
        $curr = Get-SourceStamp
        if ($curr.Time -gt $last.Time) {
            # Brief debounce so editors finish writing temp/rename saves
            Start-Sleep -Milliseconds 250
            $curr = Get-SourceStamp
            $last = $curr
            $rel = $curr.File.Replace($repoRoot + '\', '')
            Write-Host "`n[dev] Change detected: $rel" -ForegroundColor Yellow
            Invoke-DevBuild -LaunchApp (-not $NoLaunch) | Out-Null
        }
    }
} finally {
    $exePath = Join-Path $BuildDirectory 'ProjectLauncher.exe'
    if (Test-Path $exePath) { Stop-DevApp -ExePath $exePath }
}
