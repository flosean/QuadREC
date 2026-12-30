# QuadREC Flight requirements

Flight controls one camera over Bluetooth and reports the camera’s state to Betaflight. The [handheld Remote](remote.md) has its own controls, storage and firmware.

## Camera control

- Include Action 2, DJI R SDK, GoPro and Osmo Nano in each [Flight build](build-and-flash.md). Persist the selected protocol. Default to Action 2 and remember up to [five verified Action 2 cameras](action2.md#switching-between-cameras) in order of last use. A sixth verified camera replaces the least recently used entry. Keep one target for each other protocol.
- Verify the selected address, address type and live camera status before saving a replacement. A failed pairing must preserve the existing profile. Report a failed save.
- Require a valid camera state before issuing recording commands. Reject duplicate requests while busy. Confirm recording and saving from camera feedback. Show missing or stale data as unknown.
- Reconnect to the saved target after a restart or loss of range. Link loss alone must never trigger STOP. Apply the [pending stop rules](camera-settings.md#changing-batteries) after reconnect or restart.
- Keep the [Action 2](action2.md), [DJI R SDK](camera-settings.md#dji-r-sdk-startup-wake), [GoPro](gopro.md) and [Nano](osmo-nano.md) pairing and status formats independent. Verify each camera and firmware combination on hardware.

## Flight controller and indicators

- Use the [board-specific UART pins](betaflight-setup.md#default-wiring) and MSP at 115200. Confirm Betaflight identity, MSP API 1.47 or higher in the 1.x series, complete mode mapping and valid FC data before acting.
- USER1 is the default. In USER mode require a stable inactive baseline for 200 ms after startup or recovery. Support USER1–USER4 and the [five recording modes](camera-settings.md#recording-modes).
- Flight reads MSP status and writes temporary OSD text only. Keep FC configuration changes in the separate desktop tool with explicit approval and readback.
- Default to two 16-character Custom Messages. Four-line mode takes ownership of lines 3 and 4. Clear previously owned lines when switching back. Prioritize warnings and pending commands.
- The [C3-Zero LED](esp32-c3-zero.md#controls) and C6 display must distinguish standby, recording, unknown status and maintenance. BOOT actions take effect on release.

## Settings and updates

- Store validated settings and report saved and active values separately. Preserve pairings during normal updates. Link Pause disables BLE and clears owned OSD lines.
- Reject unsafe maintenance while armed or during recording, saving, unresolved commands and conflicting operations. Wi-Fi maintenance suspends FC and camera communication.
- Validate the [board, image and layout](passthrough.md#board-and-package-identity) before selecting an update. Confirm the running version and build fingerprint after restart. Preserve USB recovery.

## Acceptance

Run the [hardware checklist](user-journey.md#7-hardware-acceptance-checklist) for each target. Record confirmed results separately from simulations in [verification status](verification-status.md).
