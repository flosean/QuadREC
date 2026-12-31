# Set up and use QuadREC Flight 2.0.3

Remove the propellers. Keep the flight controller (FC) disarmed and the camera in view. Start with a charged camera in video mode. Record a short clip on the camera itself to check storage and playback.

## 1. Check your equipment and wiring

Disconnect power. Follow the [pin table for your board](betaflight-setup.md#default-wiring). Use a spare 3.3 V UART at 115200 baud, cross TX and RX and connect ground. Keep battery voltage and 5 V off the signal pins. Check the power circuit before combining supplies.

| Connect to | Use it for |
| --- | --- |
| ESP32 USB | First installation, recovery and serial logs |
| FC USB | Betaflight setup, camera pairing, settings and updates |
| Module Wi-Fi | Settings and local updates with camera and FC control paused |

## 2. Install the ESP32 firmware

- **New C3-Zero or C6-LCD** — Connect the ESP32 by USB. Open the [installer](https://flosean.github.io/QuadREC/install.html) in desktop Chrome or Edge, choose **Detect ESP32** and confirm the printed model. Wait for verification and restart. Check the LED or LCD.
- **QuadREC Mini C3** — Use [Expert mode](../tools/web-configurator/README.md#expert-mode) for first installation via USB–TTL. Use the [Mini C3 update](build-and-flash.md#release-packages) through FC USB or the adapter. Never select a C3-Zero image.
- **Already installed** — Continue with Betaflight setup. For manual installation, see [packages and builds](build-and-flash.md).

## 3. Configure Betaflight

Use Betaflight 2025.12 or later with MSP API 1.47 or newer in the 1.x series. Connect FC USB and back up your settings.

1. In **Ports**, enable MSP at 115200 on the UART wired to QuadREC. Save and reboot.
2. In **Modes**, assign a two-position AUX switch to **USER1**. Verify that the switch moves in and out of the range. For USER2–USER4, select the same USER in QuadREC.
3. In the active **OSD** profile, position Custom Messages 1 and 2. Add 3 and 4 for [four-line output](camera-settings.md#four-line-osd). Save and close Betaflight Configurator.

If USER1 is missing, check [PinioBox assignments](betaflight-setup.md#flight-controller-setup) before editing them. The [desktop AUX detector](../tools/web-configurator/README.md#find-the-recording-switch) can identify the channel and check the assigned range.

## 4. Select and pair a camera

Wake the target camera and disconnect competing apps or remotes. QuadREC uses one camera at a time. Starting with 2.0.1 it remembers up to [five Action 2 cameras](action2.md#switching-between-cameras) and one target for each other protocol. Action 2 is the default.

1. Close serial tools and check that the module has power. Some FCs leave peripherals unpowered over USB. Open the [configurator](https://flosean.github.io/QuadREC/) in desktop Chrome or Edge.
2. On **Device**, choose the wired UART from the dropdown. For example, choose **UART2** for TX2 and RX2 even if another UART also has MSP enabled. Click **Select FC USB port** and choose the flight controller.
3. Open **Settings → Camera model or protocol**. If changed, select **Save camera and restart**. Allow the startup scan to finish.
4. A saved camera reconnects automatically. To pair a new one, put it in pairing mode. Choose **Find cameras**, check its Bluetooth address and click **Pair selected camera**. Follow the prompt below.
5. Confirm the camera is connected. If supported, open **Recording**, click **Start recording**, wait for **Recording**, then click **Stop recording**. Check the camera has finished saving. This tests the camera link. Test the radio separately in step 5 below.
6. On **Device**, choose **Disconnect**. Remove every FC power supply, including USB, to exit passthrough and restore the switch and OSD.

| Camera | Selection | First connection |
| --- | --- | --- |
| [DJI Action 2](action2.md) | DJI Action 2 | Accept the prompt on the camera. Select video for the first test. |
| DJI Action 4, Action 5 Pro, Action 6 or Osmo 360 | DJI R SDK | Compare the four-digit code on the camera with the manager, C6 LCD or C3 USB log. Approve on the camera and select video. |
| [GoPro](gopro.md) | GoPro | Enter App or Bluetooth pairing mode. Select the Video preset group. |
| [DJI Osmo Nano](osmo-nano.md) (experimental) | DJI Osmo Nano | Wake manually and select normal video. Have the Vision Dock available to check the four-digit code. |

If pairing fails, wait for the camera to become idle and try [selecting it by address](passthrough.md#choose-a-specific-camera). If several cameras share a name, switch off the others. Check which camera reconnects after restarting.

## 5. Record and check the result

The default USER mode follows stable switch changes. If the switch is active at startup or after signal recovery, hold it inactive for at least 200 ms before switching on. Establishing this initial position leaves an existing recording running.

| Action | Expected result |
| --- | --- |
| Switch USER on | One start request. Wait for `CAM REC` and check the camera. |
| Switch USER off | One stop request. Wait for saving to finish and confirm standby. |
| Use the camera button | OSD follows the camera. In USER mode, the module waits for a new switch change before issuing another request. |
| Request a start in Action 2 photo standby | By default, select video manually. The optional [automatic switch](action2.md) requires confirmed video mode and a new idle status before starting. |

ARM can start on arming and stop 0–30 seconds after disarming. Each action has its own enable switch. Rearming cancels the countdown. Button uses a momentary USER input. Combi combines that input with ARM. Pressing USER during a Combi countdown keeps recording. A manual BOOT stop skips the delay. Off disables FC automation. See [recording modes and pending stops](camera-settings.md#recording-modes).

### BOOT button

Let the ESP32 boot normally first. Holding BOOT at power-on can enter download mode. Each gesture takes effect **on release**.

| Hold time | Action |
| --- | --- |
| 60 ms to under 1.2 seconds | Toggle recording when status is known and the camera is ready. During Action 2 session setup or rejection, retry pairing. |
| 1.2 to under 8 seconds | Request pairing or resume [Link Pause](camera-settings.md#link-pause). |
| 8 seconds or longer | Request Wi-Fi maintenance without triggering pairing first. |
| 1.2 seconds or longer while in Wi-Fi mode | Exit Wi-Fi when no update is in progress. |

Disarm and confirm the camera has stopped before maintenance. Known armed, failsafe or stale FC status blocks ground operations. Recording, saving, pending commands and unresolved recording results can also block them. A pending stop blocks Wi-Fi entry. A module that has never received FC status cannot confirm the FC is disarmed.

### Understand the indicators

| Message | Action |
| --- | --- |
| `REC STARTING` or `REC STOPPING` | Wait for camera confirmation. A command acknowledgment does not confirm that a file exists. |
| `CAM STATUS ?` or `STATUS UNKNOWN` | Check the camera mode and connection. Neither idle nor recording has been confirmed. |
| `CAM BUSY` | Allow saving or other work to finish before pressing again. |
| `CAM NO LINK` | Check camera power, range, pairing and the selected protocol. |
| `!REC FAILED`, `!NOT STOPPED` or `!REC UNKNOWN` | QuadREC could not confirm the start, stop or final state. Check the camera directly. Avoid repeated toggles. |
| `!REC STOPPED` | QuadREC saw a stop it did not request. This can include the camera's own button. Check the clip. |

Storage, mode, temperature and time warnings can replace the main status. A tilde marks estimated elapsed time on Action 2. Unavailable telemetry appears as unknown.

Check the [C3-Zero LED](esp32-c3-zero.md#controls) or the C6 display. On QuadREC Mini C3, steady red and green together indicate Link Pause.

Record a separate clip with BOOT, USER and the camera button. Stop, wait for saving to finish and play back each file.

## 6. Recover connections and maintain the module

| Problem | Recovery |
| --- | --- |
| BLE disconnects | Link loss alone does not stop recording. A saved target reconnects. With valid FC input, a queued USER request can run when the camera returns. Check the switch and camera. |
| UART or receiver signal fails, or FAILSAFE activates | No new command is inferred from loss of signal. Return USER to inactive. A previously accepted stop or disarm delay can survive and be evaluated when valid status returns. |
| OSD appears frozen | The FC can retain the last message after ESP32 power or UART loss. A frozen `CAM REC` cannot prove the module is online. |
| USER or BOOT stops responding during management | Camera controls pause without sending a stop. Keep the camera idle during maintenance. If control stays unavailable afterward, power-cycle the FC. |
| Changing the USB port or UART | The Python GUI clears the previous passthrough and settings state. Select **FC is already in passthrough** only if that FC still forwards the UART. Clear it after a power cycle and choose **Read status** again. |
| Manager disconnects unexpectedly | Wait about 30 seconds for the previous session to expire before reconnecting. Read back the actual state. |
| The manager rejects a save or update | Confirm the camera has stopped and finished saving. Return to video mode where required. After an unknown or failed stop, reconnect and confirm standby. Turning the camera off cannot confirm success. |
| Link Pause is active | Pairings are retained, BLE is off and owned OSD lines are cleared. Resume in the manager or with BOOT, then establish the inactive USER position. |

### Settings and phone access

[Wi-Fi maintenance](../tools/web-configurator/README.md#use-wi-fi-on-a-phone) pauses Bluetooth and FC control. Save the hotspot details over USB first. Use [reset options](../tools/web-configurator/README.md#reset-the-module) only after checking which settings and pairings will be lost.

### Firmware updates and recovery

Use [Tools → Update QuadREC firmware](../tools/web-configurator/README.md#update-the-module). Keep power connected until restart verification finishes. If a transfer is interrupted, reconnect and check the installed version and build fingerprint before retrying. An early startup failure can trigger rollback when a valid previous image exists. For an unbootable Waveshare board, follow [USB recovery](build-and-flash.md#install-over-esp32-usb).

## 7. Hardware acceptance checklist

Record the board, firmware fingerprint, FC and Betaflight versions, camera model and camera firmware. Check each combination separately. [Software results](verification-status.md) do not establish hardware acceptance.

- [ ] Test startup with the camera on and off. Pair, cancel, deny and retry. Restart each device ten times and verify the saved target.
- [ ] Run the [recording checks](testing.md#recording), including BOOT, USER, camera buttons, delays, reconnects and file playback.
- [ ] Verify AUX ranges, OSD placement in the goggles, live telemetry and warnings. Check each physical display and LED.
- [ ] Interrupt Bluetooth, UART and receiver input. Check for stale OSD text, missed stops or duplicate requests.
- [ ] Check Link Pause, Wi-Fi expiry, reset scopes and saved settings after restart. Verify camera control after leaving passthrough.
- [ ] Run the [update and recovery tests](testing.md#updates-and-recovery). Record power interruptions and recovery separately.
