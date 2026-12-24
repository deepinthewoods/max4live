# One-click Release build for ToneMapper (VST3 + Standalone) using portable MSVC + CMake + Ninja + JUCE
param(
    [string]$Config = "Release",
    [switch]$InstallToVst
)
$ErrorActionPreference = "Stop"
. "C:\Users\gubernetic\dev\tools\msvc\env.ps1"

$srcDir = $PSScriptRoot
$bldDir = Join-Path $srcDir "build"

Write-Host "=== Configuring ToneMapper ($Config) ==="
cmake -S $srcDir -B $bldDir -G Ninja `
    "-DCMAKE_BUILD_TYPE=$Config" `
    "-DCMAKE_C_COMPILER=cl.exe" `
    "-DCMAKE_CXX_COMPILER=cl.exe" `
    "-DJUCE_DIR=C:/Users/gubernetic/dev/JUCE"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== Building ToneMapper VST3 + Standalone ==="
cmake --build $bldDir --target ToneMapper_VST3 ToneMapper_Standalone -j
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$vst3 = Join-Path $bldDir "ToneMapper_artefacts\$Config\VST3\Tone Mapper.vst3"
$exe  = Join-Path $bldDir "ToneMapper_artefacts\$Config\Standalone\Tone Mapper.exe"
Write-Host "Built VST3       : $vst3"
Write-Host "Built Standalone : $exe"

if ($InstallToVst -and (Test-Path $vst3)) {
    $dst = "C:\Vst\Tone Mapper.vst3"
    if (Test-Path $dst) { Remove-Item $dst -Recurse -Force }
    Copy-Item $vst3 -Destination $dst -Recurse -Force
    Write-Host "Installed VST3 -> $dst"
}
