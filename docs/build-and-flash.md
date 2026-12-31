# QuadREC Flight 2.0.3

## Release packages

Use the [web installer](https://flosean.github.io/QuadREC/install.html) for first installation or recovery on a Waveshare board. For an installed module, use [FC USB updates](../tools/web-configurator/README.md#update-the-module). For manual installation, choose the file that matches your board.

| Board | First installation or recovery via ESP32 USB | Update via FC USB or module Wi-Fi |
| --- | --- | --- |
| ESP32-C3-Zero · 4 MB | [C3 USB](https://github.com/flosean/QuadREC/releases/download/v2.0.3/QuadREC-2.0.3-c3-usb.zip) | [C3 update](https://github.com/flosean/QuadREC/releases/download/v2.0.3/QuadREC-2.0.3-c3-update.zip) |
| ESP32-C6-LCD-1.47 · 8 MB | [C6 USB](https://github.com/flosean/QuadREC/releases/download/v2.0.3/QuadREC-2.0.3-c6-usb.zip) | [C6 update](https://github.com/flosean/QuadREC/releases/download/v2.0.3/QuadREC-2.0.3-c6-update.zip) |
| QuadREC Mini C3 · 4 MB | No USB installer | [Mini C3 update](https://github.com/flosean/QuadREC/releases/download/v2.0.3/QuadREC-2.0.3-mini-c3-update.zip) |

**QuadREC Mini C3** covers the dual-LED Mini PCB revisions R5, R6 and R7. Use `mini-c3-update.zip` starting with 2.0.3. Earlier releases used `r5-update.zip`. Older configurators may show “Mini R5 (R4 ID)”. Check [hardware verification](verification-status.md) for each revision.

For first installation via a USB–TTL adapter, follow the [Expert mode instructions](../tools/web-configurator/README.md#expert-mode). Update through the FC or the adapter. Never install the C3-Zero image on a Mini.

Compare downloads with [SHA256SUMS.txt](https://github.com/flosean/QuadREC/releases/download/v2.0.3/SHA256SUMS.txt). In PowerShell, run `Get-FileHash -Algorithm SHA256 .\QuadREC-2.0.3-c3-usb.zip` with the correct filename. Stop if the hash differs. Include the [notices archive](https://github.com/flosean/QuadREC/releases/download/v2.0.3/QuadREC-2.0.3-notices.zip) when redistributing firmware.

### Install over ESP32 USB

1. Remove propellers, disconnect the flight battery and close any serial monitor. Connect the ESP32 directly by USB and confirm the board label.
2. Extract the **USB ZIP**. Keep the folder structure and run the command in `INSTALL.md` from the directory containing `flash_args`. The full installation writes the bootloader, partition table, OTA data and application.
3. Wait for verification. Restart with BOOT released, confirm `QuadREC 2.0.3` in the USB log and [configure Betaflight](user-journey.md#3-configure-betaflight).

If automatic download fails, hold BOOT, press and release RESET, then release BOOT. Check whether the serial port changed. A full chip erase removes settings and saved pairings.

### Update an installed module

Keep the **update ZIP** intact. Select it in the [configurator](../tools/web-configurator/README.md#update-the-module) or [Python manager](passthrough.md#update-packages). Keep power connected until the module restarts and the tool verifies the version and build fingerprint.

## Board builds and first USB installation

Use ESP-IDF v5.5.5 with its RISC-V tools. For the exact release source, check out [tag v2.0.3](https://github.com/flosean/QuadREC/tree/v2.0.3). The [Remote S3 build](remote.md) has its own project and toolchain.

In an ESP-IDF PowerShell terminal, run the command for your board from the repository root.

```powershell
.\tools\passthrough.ps1 -Board c3
.\tools\passthrough.ps1 -Board c6
.\tools\passthrough.ps1 -Board mini-c3
```

The `mini-c3` profile builds `build-passthrough-mini-c3/rotorrec_c3_mini_r4.bin`. The application ID stays fixed for OTA compatibility. The legacy `-Board r4` command still uses its original build directory. C6 downloads LVGL on the first build. C3 builds exclude LCD dependencies.

Before reusing a build, check `project_name`, `target` and `project_version` in its `project_description.json` against the intended [board profile](architecture.md#board-builds) and version. A build directory can contain an older image. Verify the application ID and ELF fingerprint against the intended build before flashing. If you cannot confirm the match, rebuild from the intended source and verify again.

To flash a C3-Zero from source, replace `COMxx` with the ESP32 port. For C6-LCD use `-Board c6`. Exit the monitor with **Ctrl+]**.

```powershell
.\tools\passthrough.ps1 -Board c3 -IdfArguments @('-p','COMxx','flash','monitor')
```

For other ESP-IDF shells, the equivalent Waveshare builds are

```sh
idf.py -B build-passthrough-c3 -DIDF_TARGET=esp32c3 -DSDKCONFIG=build-passthrough-c3/sdkconfig -DSDKCONFIG_DEFAULTS=config/sdkconfig.c3-zero.defaults build
idf.py -B build-passthrough-c6 -DIDF_TARGET=esp32c6 -DSDKCONFIG=build-passthrough-c6/sdkconfig -DSDKCONFIG_DEFAULTS=sdkconfig.defaults build
```

The root [CMake project](../CMakeLists.txt) reads [version.txt](../version.txt) and checks the board pins, partition layout and rollback configuration. In the default IDF debug profile it uses `-O2` and optional ccache for application components. Use `-DQUADREC_OPTIMIZE=OFF` or `-DQUADREC_CCACHE=OFF` to disable them. See [packaging a local update](passthrough.md#update-packages).

## Host tests

Use Visual Studio C++ Build Tools, the Windows SDK, Python 3.10+ with Tk and Node.js 24. From the repository root run

```powershell
python -m pip install pyserial==3.5
.\tools\test-all.ps1
python tests/test_manager_gui.py
node --test tests/test_web_configurator.mjs tests/test_bf_setup.mjs
python tests/test_release_selection.py
```

[Website tests](../tools/web-installer/README.md) include the published packages. See [verification status](verification-status.md) for physical checks.
