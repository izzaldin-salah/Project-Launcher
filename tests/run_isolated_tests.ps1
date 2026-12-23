param(
    [string]$BuildDirectory = (Join-Path $PSScriptRoot '../build'),
    [string]$SlintDirectory = '',
    [string]$Compiler = '',
    [string]$Generator = ''
)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$arguments = @('-S', $source, '-B', $BuildDirectory, '-DCMAKE_BUILD_TYPE=Release')
if ($SlintDirectory) { $arguments += "-DSlint_DIR=$SlintDirectory" }
if ($Compiler) {
    $compilerPath = (Get-Command $Compiler -ErrorAction Stop).Source
    $env:PATH = (Split-Path $compilerPath) + ';' + $env:PATH
    $arguments += "-DCMAKE_CXX_COMPILER=$compilerPath"
}
if ($Generator) { $arguments += @('-G', $Generator) }
& cmake @arguments
if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed' }
& cmake --build $BuildDirectory --config Release --parallel 2
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
& ctest --test-dir $BuildDirectory -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
