$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
$install = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$install) { throw 'MSVC C build tools are required for native tests.' }
$vcvars = Join-Path $install 'VC\Auxiliary\Build\vcvars64.bat'
$build = Join-Path $root 'build-remote-tests'
New-Item -ItemType Directory -Path $build -Force | Out-Null
Push-Location -LiteralPath $build
try {
    $app = '../apps/remote/main'
    $camera = '../components/quadrec_camera/camera'
    $flags = "/nologo /std:c11 /utf-8 /W4 /WX /I$app /I$camera"
    $common = @("$app/remote_input.c", "$app/remote_session.c", "$app/remote_book.c",
                 "$app/remote_app.c", "$app/remote_scene.c", "$camera/recording_feedback.c",
                 "$camera/camera_metrics.c")
    $sources = $common + '../tests/remote_test.c'
    $native = 'call "{0}" >nul && cl {1} /Fe:remote_test.exe {2} && .\remote_test.exe' -f $vcvars, $flags, ($sources -join ' ')
    & cmd.exe /d /s /c $native
    if ($LASTEXITCODE -ne 0) { throw "Remote tests failed: $LASTEXITCODE" }
    $flags += ' /experimental:c11atomics /DQUADREC_SELECTED_LINK /D_CRT_SECURE_NO_WARNINGS /I../tests /I../components/quadrec_camera /I../main /I../components/dji_camera_sdk/logic'
    $sources = $common + '../tests/remote_boot_test.c'
    $native = 'call "{0}" >nul && cl {1} /Fe:remote_boot_test.exe {2} && .\remote_boot_test.exe' -f $vcvars, $flags, ($sources -join ' ')
    & cmd.exe /d /s /c $native
    if ($LASTEXITCODE -ne 0) { throw "Remote boot tests failed: $LASTEXITCODE" }
    $sources = @("$camera/dji/dji_duml.c", "$camera/dji/dji_action2_status.c", '../tests/dji_action2_test.c')
    $flags += ' /I../main/camera'
    $native = 'call "{0}" >nul && cl {1} /Fe:remote_action2_test.exe {2} && .\remote_action2_test.exe' -f $vcvars, $flags, ($sources -join ' ')
    & cmd.exe /d /s /c $native
    if ($LASTEXITCODE -ne 0) { throw "Remote Action 2 tests failed: $LASTEXITCODE" }
    $flags += ' /I../components/dji_camera_sdk/ble'
    $sources = @("$camera/dji/dji_duml.c", '../tests/dji_nano_test.c')
    $native = 'call "{0}" >nul && cl {1} /I{2}/dji /Fe:remote_nano_test.exe {3} && .\remote_nano_test.exe' -f $vcvars, $flags, $camera, ($sources -join ' ')
    & cmd.exe /d /s /c $native
    if ($LASTEXITCODE -ne 0) { throw "Remote Nano tests failed: $LASTEXITCODE" }
    $flags += ' /I../components/dji_camera_sdk/protocol'
    $native = 'call "{0}" >nul && cl {1} /Fe:remote_rs_sdk_test.exe ../tests/dji_rs_sdk_test.c && .\remote_rs_sdk_test.exe' -f $vcvars, $flags
    & cmd.exe /d /s /c $native
    if ($LASTEXITCODE -ne 0) { throw "Remote R SDK tests failed: $LASTEXITCODE" }
    $sources = $common + '../tests/remote_ble_test.c'
    $native = 'call "{0}" >nul && cl {1} /Fe:remote_ble_test.exe {2} && .\remote_ble_test.exe' -f $vcvars, $flags, ($sources -join ' ')
    & cmd.exe /d /s /c $native
    if ($LASTEXITCODE -ne 0) { throw "Remote transport tests failed: $LASTEXITCODE" }
    $flags += " /I$camera/gopro"
    $sources = @("$app/remote_session.c", "$camera/recording_feedback.c", "$camera/gopro/gopro_session.c",
                 "$camera/gopro/gopro_protocol.c", '../tests/remote_gopro_test.c')
    $native = 'call "{0}" >nul && cl {1} /Fe:remote_gopro_test.exe {2} && .\remote_gopro_test.exe' -f $vcvars, $flags, ($sources -join ' ')
    & cmd.exe /d /s /c $native
    if ($LASTEXITCODE -ne 0) { throw "Remote GoPro transport tests failed: $LASTEXITCODE" }
} finally {
    Pop-Location
}
