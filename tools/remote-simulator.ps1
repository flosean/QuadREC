param([switch]$Test)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$install) { throw 'Install MSVC C and C++ Build Tools for the desktop simulator.' }
$vcvars = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
Push-Location -LiteralPath $root
try {
    $command = 'call "{0}" >nul && set "VSLANG=1033" && cmake -G Ninja -S apps/remote/simulator -B build-remote-sim -DCMAKE_BUILD_TYPE=Release && cmake --build build-remote-sim --parallel 6' -f $vcvars
    & cmd.exe /d /s /c $command
    if ($LASTEXITCODE -ne 0) { throw 'Desktop simulator build failed.' }
    if ($Test) {
        & ctest --test-dir build-remote-sim --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw 'Simulator scenario failed.' }
    }
} finally {
    Pop-Location
}
