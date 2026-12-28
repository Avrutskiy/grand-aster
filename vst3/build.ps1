param([switch]$StandardLatency)
$ErrorActionPreference = 'Stop'
Set-Location "$PSScriptRoot\.."
foreach ($line in Get-Content model.sha256) {
    $hash, $path = $line -split '\s+', 2
    if ((Get-FileHash -Algorithm SHA256 $path).Hash -ne $hash) { throw "Checksum mismatch for $path" }
}
function Run([string]$program, [string[]]$options) {
    & $program @options
    if ($LASTEXITCODE -ne 0) { throw "$program exited with $LASTEXITCODE" }
}
$env:CARGO_ENCODED_RUSTFLAGS = @('-Ctarget-feature=+avx2,+fma,+crt-static',
    "--remap-path-prefix=$HOME=/build/home", "--remap-path-prefix=$PWD=/build/grand-aster") -join [char]31
Run cmake @('-P','vst3/windows/prepare.cmake')
$env:CARGO_TARGET_DIR = "$PWD/build/windows-cargo"
Run cargo @('build','--release','--locked','-j6','--manifest-path','build/windows-source/source/Cargo.toml')
Run cmake @('-P','vst3/deps.cmake')
$cmakeRoot = $PWD.Path.Replace('\', '/')
Run cmake @('-G','Visual Studio 17 2022','-A','x64','-S','vst3','-B','build/vst',
            "-DASTER_LOW_LATENCY=$(-not $StandardLatency.IsPresent)", "-DSDK=$cmakeRoot/build/sdk","-DEIGEN=$cmakeRoot/build/eigen")
Run cmake @('--build','build/vst','--config','Release','--target','GrandAster','aster-check','validator','-j6')
$bundle = "$PWD\build\vst\VST3\Release\GrandAster.vst3"
Run "$PWD\build\vst\Release\aster-check.exe" @($bundle)
Run "$PWD\build\vst\bin\Release\validator.exe" @($bundle)
