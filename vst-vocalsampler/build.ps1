# Build TN Vocal Sampler (VST3 + Standalone + Unit Tests) using portable MSVC + CMake + Ninja + JUCE 9
param(
    [string]$Config = "Release",
    [switch]$InstallToVst
)
$ErrorActionPreference = "Stop"
. "C:\Users\gubernetic\dev\tools\msvc\env.ps1"

$srcDir = $PSScriptRoot
$bldDir = Join-Path $srcDir "build"

Write-Host "=== Configuring TN Vocal Sampler ($Config) ==="
cmake -S $srcDir -B $bldDir -G Ninja `
    "-DCMAKE_BUILD_TYPE=$Config" `
    "-DCMAKE_C_COMPILER=cl.exe" `
    "-DCMAKE_CXX_COMPILER=cl.exe" `
    "-DJUCE_DIR=C:/Users/gubernetic/dev/JUCE"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== Building TN Vocal Sampler VST3 + Standalone + Unit Tests ==="
cmake --build $bldDir --target TNVocalSampler_VST3 TNVocalSampler_Standalone VocalSamplerTests -j
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$vst3 = Join-Path $bldDir "TNVocalSampler_artefacts\$Config\VST3\TN Vocal Sampler.vst3"
$exe  = Join-Path $bldDir "TNVocalSampler_artefacts\$Config\Standalone\TN Vocal Sampler.exe"
Write-Host "Built VST3       : $vst3"
Write-Host "Built Standalone : $exe"

if ($InstallToVst -and (Test-Path $vst3)) {
    $dst = "C:\Vst\TN Vocal Sampler.vst3"
    if (Test-Path $dst) { Remove-Item $dst -Recurse -Force }
    Copy-Item $vst3 -Destination $dst -Recurse -Force
    Write-Host "Installed VST3 -> $dst"
}
