# QuadREC

Start and stop a DJI or GoPro camera from your Betaflight radio. QuadREC Flight connects an ESP32 to the flight controller (FC) over UART and to one camera over Bluetooth. Your goggles show `CAM REC` once the camera confirms recording.

**[Open the configurator](https://flosean.github.io/QuadREC/)** · [Install firmware](https://flosean.github.io/QuadREC/install.html) · [Flight 2.0.3 downloads](docs/build-and-flash.md#release-packages) · [Offline configurator](https://github.com/flosean/QuadREC/releases/download/v2.0.3/QuadREC-2.0.3-configurator.zip)

**QuadREC Remote** is a handheld ESP32-S3 controller in development. [Try the Windows simulator](docs/remote.md#try-the-simulator) or see the [hardware checklist](docs/remote-bringup.zh-TW.md). The setup below is for Flight.

## Boards and wiring

Remove the propellers and disconnect power before wiring. Use a spare bidirectional **3.3 V UART**, cross TX and RX, and connect ground. Keep 5 V and battery voltage off the signal pins.

| Flight board | TX → FC RX | RX ← FC TX | Firmware |
| --- | --- | --- | --- |
| Waveshare ESP32-C3-Zero | GPIO0 | GPIO1 | C3 USB or update |
| Waveshare ESP32-C6-LCD-1.47 | GPIO18 | GPIO19 | C6 USB or update |
| QuadREC Mini C3 | GPIO21 | GPIO20 | Expert USB–TTL installation or [Mini C3 update](docs/build-and-flash.md#release-packages) |

On C3-Zero, GPIO18 and GPIO19 are USB pins. **Never use the C3-Zero installer on a Mini.** [Wiring and UART direction](docs/betaflight-setup.md#default-wiring)

For a direct connection without a flight controller, open **Device → Expert mode**. Use **Connect to board** for settings and updates or **Flash blank board** for first installation on the hosted site. Check the [USB–TTL wiring for each task](tools/web-configurator/README.md#expert-mode).

## First installation

Use desktop Chrome or Edge. Keep the FC disarmed and make sure the camera is idle.

1. **Install via ESP32 USB.** For a new C3-Zero or C6-LCD, open the [installer](https://flosean.github.io/QuadREC/install.html), choose **Detect ESP32** and confirm the printed board model. Wait for verification. Skip this step if QuadREC is installed.
2. **Set up Betaflight.** Connect **FC USB**. Enable MSP at **115200** on the wired UART, assign a two-position switch to **USER1** and place **Custom Messages 1 and 2** in the OSD. Save and close Betaflight Configurator.
3. **Connect to QuadREC.** Check the module has power. In the [configurator](https://flosean.github.io/QuadREC/), choose the UART wired to QuadREC under **Device**, then click **Select FC USB port** and choose the flight controller.
4. **Pair the camera.** In **Device → Settings**, select the camera protocol. If changed, choose **Save camera and restart**. Wait for the startup scan to finish. Put the camera in pairing mode, choose **Find cameras**, check its Bluetooth address and choose **Pair selected camera**. Approve on the camera if prompted.
5. **Test a clip.** Choose **Disconnect** and remove all FC power, including USB, to exit passthrough. Restart with the switch low and the camera in video mode. Wait for `CAM STANDBY`, switch on and check `CAM REC`. Switch off, let the camera finish saving and play back the file.

If the OSD stops updating, check the camera directly. The FC can retain old text after losing the module.

## Camera support

Action 2 is the default. All Flight packages include the same adapters. [Pairing by model](docs/user-journey.md#4-select-and-pair-a-camera) · [Hardware test results](docs/verification-status.md)

| Camera | Select | Status |
| --- | --- | --- |
| [DJI Action 2](docs/action2.md) | DJI Action 2 | Recording and storage observed on a C6 test build |
| DJI Osmo Action 4, 5 Pro, 6 and Osmo 360 | DJI R SDK | Verify each model and camera firmware |
| [DJI Osmo Nano](docs/osmo-nano.md) | DJI Osmo Nano | Experimental. Keep the Vision Dock nearby |
| [GoPro](docs/gopro.md) | GoPro | Open GoPro BLE 2.0. Hardware testing pending |

## Updates and guides

For updates, connect through **FC USB** and open **Tools → Update QuadREC firmware**. Leave MSP at 115200. Keep power connected until the configurator verifies the restart, then power-cycle the FC.

- [Step-by-step setup and troubleshooting](docs/user-journey.md) · [Recording modes and OSD](docs/camera-settings.md)
- [USB and Wi-Fi configurator](tools/web-configurator/README.md) · [Manual downloads and builds](docs/build-and-flash.md)
- [Documentation](docs/README.md) · [Changelog](CHANGELOG.md) · [MIT license](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.md)
