param(
    [ValidateSet('build', 'size', 'reconfigure', 'menuconfig')][string]$Action = 'build'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$project = Join-Path $root 'apps/remote'
$build = Join-Path $root 'build-remote-s3'
# An exported S3 ESP-IDF shell is preferred. Also support a project-local
# toolchain installed by idf_tools.py without changing the Flight environment.
$compiler = Get-ChildItem "$root/.local/s3/tools/xtensa-esp-elf/*/xtensa-esp-elf/bin/xtensa-esp32s3-elf-gcc.exe" -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1
$oldPath = $env:PATH
Push-Location -LiteralPath $project
try {
    if ($compiler -and !(Get-Command xtensa-esp32s3-elf-gcc -ErrorAction SilentlyContinue)) {
        $env:PATH = $compiler.DirectoryName + ';' + $oldPath
    }
    & "$PSScriptRoot/idf.ps1" -IdfArguments @('-B', $build, '-DIDF_TARGET=esp32s3',
        "-DSDKCONFIG=$build/sdkconfig", '-DSDKCONFIG_DEFAULTS=sdkconfig.defaults', $Action)
    exit $LASTEXITCODE
} finally {
    $env:PATH = $oldPath
    Pop-Location
}
