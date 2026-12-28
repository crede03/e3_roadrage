param(
    [Parameter(Mandatory)][string]$Disc,
    [string]$BuildDir = (Join-Path $PSScriptRoot 'build-e3'),
    [string]$CMake = 'cmake'
)

$ErrorActionPreference = 'Stop'
$discPath = (Resolve-Path -LiteralPath $Disc).Path
$buildPath = [IO.Path]::GetFullPath($BuildDir)
function Invoke-CMake {
    & $CMake @args
    if ($LASTEXITCODE -ne 0) { throw "CMake exited with code $LASTEXITCODE" }
}

Invoke-CMake -S $PSScriptRoot -B $buildPath -A x64
Invoke-CMake --build $buildPath --config Release --target qilin
$liftPath = Join-Path $buildPath 'e3-gen'
& (Join-Path $buildPath 'Release/qilin.exe') lift $discPath --any-build --out $liftPath
if ($LASTEXITCODE -ne 0) { throw "The local game lift exited with code $LASTEXITCODE" }
Invoke-CMake -S $PSScriptRoot -B $buildPath "-DQILIN_ROADRAGE_E3_GEN_DIR=$liftPath"
Invoke-CMake --build $buildPath --config Release --target roadrage_e3
Write-Output (Join-Path $buildPath 'Release/roadrage_e3.exe')
