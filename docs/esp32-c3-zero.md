# ESP32-C3-Zero

The headless QuadREC board uses the Waveshare ESP32-C3-Zero (C3FH4, 4 MB flash). It shares camera and Betaflight logic with C6 and does not compile LCD or LVGL dependencies.

## Controls

- Short-press BOOT (GPIO9): toggle recording when ready.
- Hold BOOT for 1.2 to under 8 seconds and release to pair while idle or resume Link Pause.
- Hold BOOT for at least 8 seconds after startup and release for [Wi-Fi maintenance](../tools/web-configurator/README.md#use-wi-fi-on-a-phone).
- RESET: restart the module.
- USB logs: connection status, battery level, and R SDK pairing code.
- GPIO10 RGB: indication based on actual camera status.

| Indicator | Meaning |
| --- | --- |
| Steady green | Connected with confirmed standby status |
| Slow green blink | Camera reports recording |
| Slow red blink | Disconnected, scan failed, or pairing rejected |
| Fast red blink | Scanning, pairing, or reconnecting |
| Fast yellow blink | Waiting for valid status, command confirmation, or camera storage |
| Steady blue | Link Pause. Hold BOOT for 1.2 seconds and release to resume |
| Flashing blue | Wi-Fi maintenance |

Slow blinking is 1 second on and 1 second off; fast blinking is 0.2 seconds on and 0.2 seconds off. This board uses RGB byte order. Visual verification of the color correction remains open; other WS2812 boards may use a different order.

## Wiring

Remove the propellers and disconnect power before wiring. Follow [Betaflight setup](betaflight-setup.md) before pairing.

| C3-Zero | Flight controller |
| --- | --- |
| GP0 (UART1 TX) | RX on an unused MSP UART |
| GP1 (UART1 RX) | TX on the same MSP UART |
| GND | GND |

Use 115200 baud, 8N1, non-inverted 3.3 V logic. GP0 and GP1 are GPIO identifiers, not physical pin numbers. UART0 GP21/GP20 is not used by default to keep boot messages out of MSP traffic. Do not reuse C6 GPIO18/19 wiring: these pins provide USB on C3.

Initially power the board over USB. Never connect battery voltage or 5 V to GPIO pins. GPIO2/8/9 are boot-related, GPIO10 drives the LED, and GPIO12-17 serve flash; the firmware rejects these pins for the Betaflight UART.

## Build and flash

Choose the [C3-Zero USB package](build-and-flash.md#release-packages) or the [`c3` source build](build-and-flash.md#board-builds-and-first-usb-installation). The C6 firmware and Mini update use different board profiles.

## First pairing and checks

1. Connect USB and confirm the log identifies the C3 board and UART GPIO0/1. Check [automatic direction](betaflight-setup.md#automatic-uart-direction) after the FC powers up.
2. Turn off other camera remotes and turn on the camera near the module.
3. The default is Action 2. [Select the protocol and pair](user-journey.md#4-select-and-pair-a-camera) for your model. Check any confirmation prompt on the camera.
4. Check the Bluetooth icon, actual recording control, and battery level. Then test independent restarts and out-of-range recovery.

Action 2 standby and battery reception have been verified on C3. Betaflight UART and OSD have also been confirmed working on real hardware by the project owner. See [verification status](verification-status.md) for remaining operational and RGB checks.

Hardware reference: [Waveshare C3-Zero documentation](https://docs.waveshare.com/ESP32-C3-Zero).
