# Build all TN VST3 + Standalone plugins using portable MSVC + CMake + Ninja + JUCE 9
param(
    [string]$Config = "Release",
    [switch]$InstallToVst
)
$ErrorActionPreference = "Stop"
. "C:\Users\gubernetic\dev\tools\msvc\env.ps1"

$srcDir = $PSScriptRoot
$bldDir = Join-Path $srcDir "build"

Write-Host "=== Configuring TN VST3 Plugin Suite ($Config) ==="
cmake -S $srcDir -B $bldDir -G Ninja `
    "-DCMAKE_BUILD_TYPE=$Config" `
    "-DCMAKE_C_COMPILER=cl.exe" `
    "-DCMAKE_CXX_COMPILER=cl.exe" `
    "-DJUCE_DIR=C:/Users/gubernetic/dev/JUCE"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "=== Building TN Note Dropper, TN Mite, TN Morphling, TN Morphling Synth ==="
cmake --build $bldDir --target `
    TNNoteDropper_VST3 TNNoteDropper_Standalone `
    TNMite_VST3 TNMite_Standalone `
    TNMorphling_VST3 TNMorphling_Standalone `
    TNMorphlingSynth_VST3 `
    -j
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$artefacts = @(
    @{ Target = "TNNoteDropper";    Name = "TN Note Dropper.vst3" },
    @{ Target = "TNMite";           Name = "TN Mite.vst3" },
    @{ Target = "TNMorphling";      Name = "TN Morphling.vst3" },
    @{ Target = "TNMorphlingSynth"; Name = "TN Morphling Synth.vst3" }
)

foreach ($a in $artefacts) {
    $src = Join-Path $bldDir "$($a.Target)_artefacts\$Config\VST3\$($a.Name)"
    Write-Host "Built VST3 : $src"
    if ($InstallToVst -and (Test-Path $src)) {
        $dst = Join-Path "C:\Vst" $a.Name
        if (Test-Path $dst) { Remove-Item $dst -Recurse -Force }
        Copy-Item $src -Destination $dst -Recurse -Force
        Write-Host "Installed  -> $dst"
    }
}
