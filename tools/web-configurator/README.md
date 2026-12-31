# QuadREC Configurator

Open the [configurator](https://flosean.github.io/QuadREC/) in desktop Chrome or Edge. For offline use, extract the [Flight 2.0.4 desktop ZIP](https://github.com/flosean/QuadREC/releases/download/v2.0.4/QuadREC-2.0.4-configurator.zip) and open `index.html`. Keep `bf-setup.html` beside it. The desktop ZIP cannot be flashed to a module.

| Task | Connection |
| --- | --- |
| [Install or recover a C3-Zero or C6-LCD](https://flosean.github.io/QuadREC/install.html) | ESP32 USB |
| [Pair a camera](#connect-over-usb) or [update QuadREC](#update-the-module) | Flight controller (FC) USB |
| [Change settings on a phone](#use-wi-fi-on-a-phone) | Module Wi-Fi |
| [Identify an AUX switch](#find-the-recording-switch) or [position OSD messages](#position-the-betaflight-osd) | FC USB outside passthrough |

## Expert mode

On the Device page, select **Expert mode** at the bottom left to work without the flight controller. Remove propellers, disconnect the flight battery and isolate the FC from the module. With power off, connect a 3.3 V USB–TTL adapter and common ground. Use a separate regulated supply rated for the board. Leave the adapter’s VCC, DTR and RTS disconnected.

| Board | Setup and updates · board TX / RX | First installation · board TX / RX |
| --- | --- | --- |
| QuadREC Mini C3 · 4 MB | GPIO21 / GPIO20 | GPIO21 / GPIO20 |
| C3-Zero · 4 MB | GPIO0 / GPIO1 | GPIO21 / GPIO20 |
| C6-LCD · 8 MB | GPIO18 / GPIO19 | GPIO16 / GPIO17 |

Connect board TX to adapter RX and board RX to adapter TX. The setup column assumes default UART direction. Download pins are fixed.

- **Running QuadREC** — Start with BOOT released. Choose **Connect to board** and select the adapter. The hosted configurator opens at 115200 baud. Updates in **Tools** use compression and test 921600 baud on compatible firmware. If the speed probe times out, the configurator checks communication at 115200 before writing. After restart it verifies the firmware at 115200. The 2.0.4 desktop ZIP supports the same transfer mode.
- **Blank board or recovery** — On the hosted site, choose **Flash blank board**. Select the physical model and adapter. Keep the adapter plugged in. Hold BOOT while resetting or powering up the board, then release BOOT. Check the label before confirming installation. Both C3 boards report the same chip and capacity. After verification, turn off power, switch to the setup pins and start with BOOT released.

The installer connects at 115200 baud and tests 921600 before writing. If the speed test fails, it returns to 115200. Repeat the BOOT sequence if prompted. The progress bar shows compressed transfer speed and estimated transfer time. Wait for verification to finish. If a fast write fails, choose **Retry at 115200 baud** and confirm again. For another board, check the model and choose **Use same adapter**.

See Espressif’s [serial wiring](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/esptool/serial-connection.html) and [manual download mode](https://docs.espressif.com/projects/esptool/en/latest/esp32c3/advanced-topics/boot-mode-selection.html).

## Connect over USB

Remove the propellers, disarm the FC and wait for the camera to finish saving. Enable MSP at 115200 on the wired UART in Betaflight Configurator, then close it and any serial monitors. Check module power. Some FCs leave peripherals unpowered over USB.

1. On **Device**, choose the **QuadREC UART** wired to the module from UART1–10. For TX2 and RX2, choose **UART2**. Other MSP ports can stay enabled.
2. Choose **Select FC USB port** and select the flight controller. This starts serial passthrough. The radio switch and OSD updates pause.
3. Open **Settings → Camera model or protocol**. If you change it, choose **Save camera and restart** and wait for verification.
4. Allow a saved camera to reconnect. To pair a new one, put it in pairing mode and choose **Find cameras**. Check its Bluetooth address, click **Pair selected camera** and approve on the camera. The [scan list](../../docs/passthrough.md#choose-a-specific-camera) expires after 60 seconds.
5. Save each changed page. Choose **Disconnect**, then remove **all FC power**, including USB. Restart with the recording switch low and check a clip on the camera.

### Reconnect after an interruption

If the same FC is still powered and forwarding the same UART, select **Already in passthrough mode**. Clear it after a power cycle. If a command timed out, wait 30 seconds for the session to expire, reconnect and check the result before repeating it.

Switching pages and **Refresh status** preserve drafts. **Disconnect** lists unsaved sections so you can cancel and save them first. Reconnecting, resetting or installing firmware reloads all fields. After an unexpected USB loss, reconnect and read the device before retrying any unconfirmed action. If pairing reports a storage error, restart and verify which camera reconnects.

## Set recording controls and OSD text

To test the camera over FC USB or USB–TTL, open **Recording**. Select **Start recording**, wait for the camera to confirm **Recording**, then select **Stop recording**. Wait for **Standby** and check the clip on the camera. Disconnecting does not stop a clip. Wi-Fi pauses Bluetooth. Flight 1.5.6 and older lack this test command.

The test uses the running camera settings. It leaves drafts untouched and skips the radio trigger and stop delay. **Undo changes** restores the saved Recording fields. After setup, power-cycle the FC and test the radio and OSD separately.

In **Recording**, select USER switch, ARM, Button, Combi or Off. Match the USER range in Betaflight when required. A saved GoPro HiLight assignment reserves its USER even after changing cameras. Choose a different recording USER or change the assignment with GoPro selected. ARM and Combi allow independent start and stop settings and a 0–30 second stop delay. Choose **Save settings and restart**. See [recording modes](../../docs/camera-settings.md#recording-modes).

In **Recording → Camera link**, choose **Bluetooth transmit power** on Flight 2.0.2 or later. Medium (+9 dBm) keeps the previous default. Low (+3 dBm) and High (+15 dBm) change the module’s Bluetooth output. Save and restart to apply.

For phone control of the camera, enable **Recording → Camera link → Link Pause** and save. Disconnect the phone from the camera before clearing Link Pause and saving again. Pairings are retained.

### Check why the camera did not record

Connect over USB before restarting. Check **Device** for the last switch observation and **Tools → Control history** for starts, retries and unconfirmed stops. If the switch was high at startup, hold it low for at least 200 ms before switching on. Export diagnostics before restarting or entering Wi-Fi. Both clear the flight history.

### Camera-specific controls

- [DJI Action 2](../../docs/action2.md) can switch from idle photo mode to video on a start request if enabled. A `~` marks estimated elapsed time.
- [DJI R SDK](../../docs/camera-settings.md#dji-r-sdk-startup-wake) offers experimental wake for a saved camera. Check **Control history** after the first 30 seconds.
- [DJI Osmo Nano](../../docs/osmo-nano.md) requires manual wake. Keep the Vision Dock nearby for the first approval code.
- [GoPro](../../docs/gopro.md#hilight) supports an optional momentary USER input for HiLight. Assign it separately from recording.

### Edit the lines

In **OSD**, choose two or four lines. **Preview example** uses simulated readings. Each line fits 16 characters. Leave a template blank for its built-in layout. Keep `{state}` visible so normal status changes are easy to spot. Warnings and stop countdowns can take over line 1.

**Replace line** loads a preset. **Insert at cursor** adds a field. Switching to two lines retains the other drafts. **Load defaults** clears all four. **Save layout and restart** is available when the layout has changes or a saved layout still needs a restart. After saving, [position the matching messages](#position-the-betaflight-osd) in Betaflight. See [fields and warnings](../../docs/camera-settings.md#templates-and-warnings).

## Module UART direction

Keep **Device → Module → Wiring guide** on **Auto** unless cold-start detection fails. Check [pin direction](../../docs/betaflight-setup.md#manual-direction) and save Wi-Fi credentials before changing it. Save the direction, power-cycle and verify OSD updates. If USB passthrough fails, restore Auto via Wi-Fi.

## Use Wi-Fi on a phone

1. Over USB, select **Tools → Wi-Fi maintenance → Show Wi-Fi details** and save the network name and password.
2. Keep the FC disarmed and the camera idle. Choose **Restart in Wi-Fi mode** or hold BOOT for at least 8 seconds after normal startup and release.
3. Join the displayed `QuadREC-` hotspot. Stay connected without internet and open [the module page](http://192.168.4.1/). Select **Connect over Wi-Fi**. One client can connect at a time.
4. Save settings, edit the OSD or install a local update ZIP. Wait for verification. Choose **Exit Wi-Fi** or hold BOOT for 1.2 seconds and release when idle. Power-cycle the FC if you used USB passthrough.

**Wi-Fi suspends Bluetooth and FC communication, including ARM monitoring.** Keep the arm switch off. Closing the page leaves the hotspot running. If the session is in use, close other setup pages and allow up to 30 seconds for the previous session to expire before reconnecting. The module exits after 10 idle minutes with no active job.

## Update the module

Save any drafts and keep power connected through verification. Use the package for the detected board.

- **Online** — Connect through FC USB and open **Tools → Update QuadREC firmware**. Check the board and version, then select **Update to v…** when available.
- **QuadREC Mini C3** — For the matching published build, choose **Reinstall v2.0.4**. The 2.0.4 release lists the Mini C3 update as `QuadREC-2.0.4-mini-c3-update.zip`. Older configurators show “Mini R5 (R4 ID)”.
- **Local ZIP** — Verify the [update package](../../docs/build-and-flash.md#release-packages) against `SHA256SUMS.txt`. Keep it zipped. Select **Install local update** online or **Start update** in the offline or Wi-Fi configurator.

Leave Betaflight MSP at **115200**. The web configurator compresses USB transfers and switches to 921600 baud when supported. For a fixed-speed uncompressed transfer, enable **Use standard USB updates** under **Wiring and reconnection help** (**First installation or reconnecting?** offline) before connecting.

Wait for restart and verification of the version and build fingerprint. Then power-cycle the FC after passthrough. **Cancel update** is available before commit. If communication fails, check the installed version and fingerprint before retrying. See [transfer and recovery behavior](../../docs/passthrough.md#update-packages).

## Reset the module

Select a scope, check the confirmation box and choose **Reset and restart**.

- **Clear all camera pairings** removes every saved camera profile and BLE bond, retains settings and enables Link Pause.
- **Factory reset** also clears settings, OSD templates, pending stop requests and Wi-Fi credentials.

Over USB, the page checks for `reset_pending=0` and storage errors after restart. A factory reset over Wi-Fi removes the hotspot password and drops the connection. The page can confirm only that the request was saved. Reconnect through FC USB to verify completion.

## Find the recording switch

Use desktop Chrome or Edge. The AUX detector works independently of OSD support.

1. Remove the propellers and keep the arm switch off. Close any serial session and power-cycle the FC to exit passthrough. Turn on the radio and make sure the receiver has power and a valid link. A mapped switch can still operate connected equipment.
2. Open **Betaflight AUX and OSD setup**. With the recording switch off, choose **Connect and detect AUX** and select the FC USB port. If already connected, choose **Detect AUX channel**.
3. Wait for the prompt, move only the intended switch to the recording position and hold it until asked to return to OFF. Use just two positions of a three-position switch. The detector samples for up to 20 seconds. It expects three steady readings per position and at least 250 µs of travel.
4. **Verified** means a single USER range matches and the FC reported inactive, active and inactive again. Select that USER in QuadREC. **Suggested** gives a candidate USER and range. Check PINIO and HiLight usage, disconnect here, assign the range in Betaflight Modes, save and repeat detection. **Review required** means you should inspect the existing assignments or try another switch.

The detector reads AUX1–14, mode ranges, linked modes and live mode flags. It ignores the four sticks and stops on multiple moving channels, RX loss, failsafe or arming. It cannot check transmitter mixes, PINIO wiring or QuadREC HiLight settings directly. It sends no control, assignment or save commands. Use **Cancel detection** to stop early.

## Position the Betaflight OSD

Disconnect and power-cycle the FC to leave passthrough. Open [Betaflight AUX and OSD setup](https://flosean.github.io/QuadREC/bf-setup.html) on desktop. It supports MSP APIs 1.47, 1.48 and 1.49.

1. Choose **Connect and read flight controller** and select the FC USB port. Review the active profile, canvas and USER ranges. Configure ports and switch assignments in Betaflight Configurator.
2. Choose **Place two lines at the top left** for the default layout. This preserves the current entries for lines 3 and 4. For extended output choose **Place four lines at the top left**. You can also enter positions manually. Coordinates start at zero. Each line needs 16 columns and enabled lines cannot overlap one another.
3. Choose **Preview changes**. Confirm the bench conditions and proposed layout, then select **Apply, save and verify**. The tool checks ARM and FAILSAFE before each write and EEPROM save. It reads back positions before and after saving.
4. Power-cycle the FC and check your goggles. Other OSD elements may overlap the messages. If the connection broke during a write, read the configuration again before assuming anything was saved.

The tool lists only changed rows and skips writes and EEPROM save if everything already matches. Positions are shared across profiles. Visibility changes apply to the active profile only. The tool preserves the other profiles' visibility bits and unrelated OSD elements.

## Run the software tests

From the repository root, build the offline ZIP in `build-configurator/`, run the Node tests and start the local test server.

```sh
python tools/build_configurator.py
node --test tests/test_web_configurator.mjs tests/test_bf_setup.mjs
python -m http.server 8001 --bind 127.0.0.1
```

The Node tests cover Python wire compatibility, CRC and fragmented packets, settings, UART selection, ZIP and image checks, retries, cancellation, wrong-board rejection, lost replies, boot fingerprints and serial stream cleanup.

| Browser test | Coverage |
| --- | --- |
| [Web Serial](http://127.0.0.1:8001/tests/web-configurator-ui.html) | Connection, settings, pairing, firmware updates, cancellation and USB loss |
| [Wi-Fi at 390 px](http://127.0.0.1:8001/tests/web-configurator-ui.html?transport=wifi) | HTTP management, mobile layout and reset verification limits |
| Betaflight OSD [1.47](http://127.0.0.1:8001/tests/bf-setup-ui.html?minor=47), [1.48](http://127.0.0.1:8001/tests/bf-setup-ui.html?minor=48), [1.49](http://127.0.0.1:8001/tests/bf-setup-ui.html?minor=49) | Failed port opens, ARM protection, explicit writes, readback and reconnection |

These pages exercise the real interface with simulated devices and request no serial permissions. Physical USB, UART, radio, camera, power interruption and rollback checks remain separate. See the [verification log](../../docs/verification-status.md).

Implementation references include [Chrome Web Serial](https://developer.chrome.com/docs/capabilities/serial) and the [Betaflight serial CLI](https://github.com/betaflight/betaflight/blob/master/src/main/cli/cli.c).
