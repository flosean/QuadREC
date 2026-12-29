# Flight update and recovery tests

Record the board, firmware fingerprint, flight controller, Betaflight version, UART, host and transfer mode. Remove the propellers, disarm the FC and stop recording. Use a dedicated recovery bench for interruption tests. Back up settings and verify access to the correct recovery image first.

## Automated checks

- [Management tests](../tests/management_test.c) simulate storage and OTA operations. Check fragmented frames, CRC errors, duplicate requests, incorrect offsets, write failures and session expiry.
- [Web protocol tests](../tests/test_web_configurator.mjs) cover speed negotiation, compressed blocks, cancellation, lost replies, boot fingerprints and slot verification.
- [Release tests](../tests/test_release_selection.py) cover independent Flight and Remote releases. Missing or mismatched Mini R5 packages must block staging. The [installer tests](../tests/test_online.mjs) check USB board selection.

## Bench checks

| Action | Expected result |
| --- | --- |
| Update through FC USB twice | Both slots boot in turn. Each verified version and ELF fingerprint matches its package. Saved settings and camera targets remain available. |
| Reinstall a matching Mini R5 build | The slot changes. The application fingerprint stays the same. A failed restart cannot report success. |
| Compare standard and negotiated USB transfers | MSP remains at 115200. Record actual speed, compression and elapsed time through reboot verification. |
| Cancel before commit or disconnect during transfer | The active slot stays selected. A fresh attempt starts from the beginning. |
| Lose the final response | Reconnect and read the running image and slot before deciding whether a retry is needed. |
| Interrupt first startup before confirmation | A previously valid image boots if available. Record the boot log and verification status. |
| Exit passthrough and power-cycle the FC | MSP resumes. Verify the radio switch, OSD, camera status and playback of a new test clip. |

[Recorded results](verification-status.md) · [Protocol and timing](passthrough.md#usb-update-baseline-from-156) · [Web Serial](https://developer.chrome.com/docs/capabilities/serial)
