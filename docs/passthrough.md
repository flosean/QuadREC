# Flight management and firmware updates

Betaflight forwards settings and updates over the existing UART. Connect **flight controller (FC) USB**. Use ESP32 USB for [installation, recovery](build-and-flash.md#release-packages) and logs. No BOOT or EN wiring is required.

Remove the propellers, disarm the FC and stop recording. Check [wiring and MSP at 115200](betaflight-setup.md#default-wiring) and module power. Close Betaflight Configurator and any serial monitors.

## Open the Chrome configurator

Use the [online configurator](https://flosean.github.io/QuadREC/) in Chrome or Edge or follow the [offline and Wi-Fi instructions](../tools/web-configurator/README.md). For a source checkout, run `python -m http.server 8000 --bind 127.0.0.1 --directory tools/web-configurator` and open [localhost](http://127.0.0.1:8000/).

The browser and Python tools recognize numeric ports, named UARTs and per-slot MSP settings. When Betaflight omits a baud rate, they check the selected slot before opening passthrough. They leave FC settings unchanged.

## Open the Python manager

Requires Python 3.10+ and pyserial 3.5. The GUI also requires tkinter (included in standard Windows Python).

```sh
python -m pip install pyserial==3.5
python tools/rotorrec_manager.py gui
```

1. Connect the FC by USB.
2. Select the FC port and the UART wired to QuadREC. A blank UART field auto-selects only when exactly one hardware UART is configured for MSP. The tool never probes every attached peripheral.
3. Use **Read status**, **Save camera & restart**, **Pair camera**, or **Update firmware**.
4. Read status to populate the actual camera selection and settings. After the first connection, the GUI checks “already in passthrough” automatically for subsequent operations. Changing the port or UART clears that check. Clear it manually after a power cycle.
5. When finished, power-cycle the **FC** to leave passthrough and restore MSP/OSD/USER control. Restarting only the ESP cannot exit FC passthrough.

If an operation loses its connection, an abandoned session expires in 30 seconds. Reconnect using the already-in-passthrough option, or power-cycle the FC for a fresh connection. The window stays open during an operation. **Cancel update** stops before commit. An in-flight packet may finish first.

## Camera selection

| Selection | Meaning |
| --- | --- |
| `action2` | DJI Action 2 DUML (default) |
| `dji-rsdk` | DJI R SDK for Action 4, Action 5 Pro, Action 6 and Osmo 360 |
| `gopro` | Open GoPro BLE 2.0. Hardware validation pending |
| `nano` | [DJI Osmo Nano](osmo-nano.md) experimental DUML. Requires `nano_capable=1`, manual wake and normal video mode. |

Saving writes one NVS setting and restarts the ESP. Only the selected adapter initializes BLE. For saved targets and the Action 2 exception, see [camera selection](user-journey.md#4-select-and-pair-a-camera). Changing brands preserves other profiles. GoPro must be in Video mode for recording.

### Choose a specific camera

Pair over FC USB. Exit Wi-Fi maintenance first. Let startup discovery finish, leave the existing camera idle, wake the replacement and put it in pairing mode. On a fresh module, keep unrelated cameras out of pairing mode during startup. The BOOT button and normal startup still use automatic discovery.

- In the browser click **Find cameras**, check the address and choose **Pair selected camera**. In the Python GUI use **Read status**, **Scan nearby**, the device dropdown and **Pair camera**.
- The five-second scan lists up to eight matching advertisements by signal strength. Nothing is preselected. Names can be missing, shortened or identical. If unsure, switch off other cameras and scan again. Action 2 and R SDK advertisements can overlap. The selected adapter checks the protocol during pairing.
- Confirm any prompt on the camera. The module verifies the address, address type and live camera status before saving. Cancelling the list or failing verification leaves the saved target intact. After opening the picker, a module without a saved target waits for an explicit pairing request until reboot. A previously connected camera may need to reconnect. A storage error requires checking which camera reconnects after restart.
- Python scans again when pairing and matches the full address and type. If a random address changes, rescan. The type suffix is `/0` for public or `/1` for random.

Management pauses automatic recording commands and button actions. It does not send STOP on connection or disconnection. Camera changes, reboot and update are rejected while recording, saving or a camera command is pending. Unresolved recording-unknown/stop-failed feedback also blocks these operations after disconnection. Keep the camera idle during maintenance. Known armed/failsafe or stale FC state rejects a new management session without suspending flight operation.

Place global options before the CLI command.

```sh
python tools/rotorrec_manager.py --port COM7 --uart 2 info
python tools/rotorrec_manager.py --port COM7 --direct camera action2
python tools/rotorrec_manager.py --port COM7 --direct scan
python tools/rotorrec_manager.py --port COM7 --direct pair --address AA:BB:CC:DD:EE:FF/1
```

`--direct` means the FC is already forwarding this UART. Select the FC USB port. Replace the example address with a result from `scan`. Python waits up to 140 seconds for a selected camera. Confirm recording separately on the camera.

## Update packages

Download the [update ZIP for your board](build-and-flash.md#release-packages). Keep the ZIP intact and select it in the manager. The full USB installation package cannot be used for this step.

If you built the firmware locally, use `pack` to create an update ZIP. The second command sends it through the FC on COM7, UART2. Substitute your port and UART or use `--direct` if the FC is already in passthrough.

```sh
python tools/rotorrec_manager.py pack build-passthrough-c3/rotorrec_esp32c3.bin build-passthrough-c3/quadrec-c3-update.zip
python tools/rotorrec_manager.py --port COM7 --uart 2 update build-passthrough-c3/quadrec-c3-update.zip
```

For C6 use `build-passthrough-c6/rotorrec_esp32c6.bin`. For QuadREC Mini C3, use the version in the application image for `X.Y.Z`.

```sh
python tools/rotorrec_manager.py pack build-passthrough-mini-c3/rotorrec_c3_mini_r4.bin QuadREC-X.Y.Z-mini-c3-update.zip
```

Only matching QuadREC app images are accepted. A ZIP contains exactly `manifest.json` and `app.bin`. The manifest includes board, protocol and layout versions, file size, SHA-256 and ELF fingerprint. These checks detect corruption and mismatches. Verify the source separately.

## Board and package identity

| Flight profile | Flash | Bytes per app slot | Published packages |
| --- | --- | --- | --- |
| C3-Zero | 4 MiB | `0x1f0000` | USB and update |
| C6-LCD | 8 MiB | `0x3f0000` | USB and update |
| QuadREC Mini C3 (`rotorrec_c3_mini_r4`) | 4 MiB | `0x1f0000` | Update only |

The [C3](../config/partitions-c3.csv) and [C6](../config/partitions-c6.csv) tables place NVS at `0x9000`, OTA data at `0xf000` and the first app at `0x20000`. A matching chip and capacity cannot distinguish a Mini from a C3-Zero. Validate the application identity too.

## Update transaction

Check the [maintenance conditions](requirements.md#settings-and-updates), board identity, layout and available space before writing the inactive slot. Keep MSP at 115200. The FC forwards data over the selected UART. Direct USB–TTL uses the [Expert connection](../tools/web-configurator/README.md#expert-mode).

The standard transfer uses up to 1024 bytes per packet and incremental erase. Both transfer modes use stop-and-wait acknowledgements. The receiver rejects incorrect offsets, oversized or mismatched images and damaged frames. An exact retransmission returns the previous response without repeating a write, pairing or settings commit. After full SHA-256 and ESP-IDF image validation, it switches the boot slot. The tool then restarts the ESP and checks both version **and ELF fingerprint** before reporting completion.

Keep access to the board’s recovery interface for bootloader or partition repair. See the [image validator](../tools/firmware_images.py) and [recovery checks](testing.md#updates-and-recovery).

### USB update baseline from 1.5.6

Keep protocol and layout at 1. The web configurator checks `fast_ota: 1` in the running module’s INFO response before negotiating faster USB transfers. The Python manager, Wi-Fi and the standard USB option use BEGIN/DATA. Standard wired transfers run at 115200.

1. For FC USB, verify the selected MSP UART at 115200. Request `serialpassthrough <port> 0 rxtx` for automatic mode. Only use high speed if Betaflight confirms variable USB line coding. Never save a different MSP speed. In Expert mode, open the USB–TTL adapter directly at 115200 and skip Betaflight CLI commands.
2. Send OTA_BAUD (26) with a little-endian 32-bit rate. The module acknowledges at the old rate. Reopen the same USB port at 921600 and verify OTA_PROBE (27) returns that rate. Before writing, a 3-second idle guard restores 115200. After a failed probe, re-establish communication before starting an update. A fixed-rate link can still send compressed blocks.
3. Z_BEGIN (28) takes the ordinary 104-byte header with the original image size and digest. The receiver allocates temporary buffers before erasing the inactive image range. Each independent zlib stream expands to 16384 bytes except for the final, possibly shorter block. Z_DATA (29) and Z_LAST (30) carry a 32-bit absolute compressed-byte offset followed by up to 1024 bytes. Z_LAST ends each block. Skip compression when unavailable or unhelpful.
4. END validates the original bytes. Never restart a transfer automatically after an ambiguous commit. Return to 115200 for boot verification. For an identical image with slot reporting, the configurator also checks that the active OTA slot changed.

An interrupted transfer leaves the selected boot image unchanged. Restart the transfer from the beginning; there is no partial resume. If transfer completion was committed but its reply was lost, the device restarts into the validated image after the session timeout. Both managers wait using a new session and verify the resulting image instead of sending an ambiguous abort. If verification still fails, inspect status before assuming the update failed or succeeded.

Two app slots and IDF rollback are enabled. On a new image's first startup, a 20-second restart timer guards initialization; after two seconds of main-loop operation, working NVS/UART service permits confirmation. Camera availability is not a health requirement. A crash/reset before confirmation returns to the previous working app. This does not guarantee recovery from every later application bug or bootloader/partition-table corruption. The initial USB-installed app has no previous valid image until a successful subsequent update exists.

At 115200 8N1, 1 MiB takes at least about 91 seconds before protocol/Flash overhead. The GUI reports actual transfer progress; do not interpret 100% bytes sent as verified boot completion.

## Developer protocol and tests

Wire layout, little endian: `RREC` magic (4), version `1` (1), command (1), nonzero session (4), sequence (4), payload length (2), payload (0–1040), CRC32 (4) over header and payload. Responses set command bit 7 and start their payload with a 32-bit ESP error code; INFO/HELLO append JSON. HELLO starts at sequence 0. Subsequent requests increment by one; one request is in flight. Different active sessions and stale/reordered requests are ignored. A partial frame expires after 300ms between bytes; the session expires after 30 seconds without an accepted request.

BEGIN is `<size:u32, layout:u32, board:char[32], version:char[32], sha256:byte[32]>`. DATA is `<offset:u32, bytes>`, maximum 1024 data bytes. Strings are NUL-padded. Camera IDs are 1=R SDK, 2=Action 2, 3=GoPro and 4=Osmo Nano. The first DATA chunk must contain the full image/app descriptor (at least 288 bytes). Bootloader and partition-table changes require USB installation and a new layout version.

| Command | Operation |
| --- | --- |
| 12 | Read telemetry JSON. Unavailable values are `null`. |
| 13, 14 | Read active and saved OSD templates (257 bytes each), or save one template block. |
| 15, 16, 17 | Read Wi-Fi credentials, enter Wi-Fi on restart or exit Wi-Fi, respectively. |
| 18 | Schedule a reset. The one-byte scope is 1 for all pairings or 2 for factory reset. |
| 23 DJI_WAKE | When INFO reports a saved R SDK target, send one enable byte (0 or 1) and the seven bytes in `wake_peer` (address and type). Read INFO again to check the target and setting. |
| 24 DIAGNOSTICS | With `diag_v=1` in INFO, read control observations and optional Nano timer bytes as JSON. This command has no request payload. |
| 25 SET_UART_DIRECTION | Only when diagnostics contains both `uart_direction` and `saved_uart_direction`, send one byte (0 Auto, 1 Standard, 2 Reversed). Read back the saved value. The active setting changes at restart. |
| 26 OTA_BAUD | Request 115200 or 921600 with a 32-bit little-endian value on a compatible USB session. Wait for the acknowledgement before switching. |
| 27 OTA_PROBE | Read the module UART speed before starting a transfer. |
| 28 Z_BEGIN | Begin a compressed update using the original 104-byte image header. |
| 29 Z_DATA, 30 Z_LAST | Send an absolute compressed offset followed by a chunk. Use Z_LAST for the last chunk of each zlib block. |
| 31 TEST_RECORDING | USB only, added in 2.0.0. Send a single target byte (1 start, 0 stop). A successful reply acknowledges the request. Poll INFO for camera confirmation. |

If INFO omits `rec_test`, the firmware lacks this command. A value of 1 means the camera can accept a shutter request at the time of the reading. Wait for valid, settled recording status and check the requested target differs from the current state. The module rechecks the request. Test clips bypass flight automation. Disconnecting never sends a stop.

The module reports optional `wake_broadcasts`, `wake_result` and `status_recovery` to diagnostics. These observations cover the current normal boot. The CLI command `python tools/rotorrec_manager.py --port COM7 uart-direction auto` restores automatic pin selection at the next startup. Replace COM7 with your port. The separate `--uart` option selects the FC port.

Use these USB commands when telemetry reports `picker_version: 1`.

| Command | USB operation |
| --- | --- |
| 19 SCAN | Reserve a new scan. |
| 20 NEARBY | Poll to start and monitor discovery. Returns JSON with `id`, `state` and a `cameras` array of name, address, type and RSSI. |
| 21 CHOOSE | Send the current ready list's little-endian 32-bit ID and one zero-based slot byte. Expires 60 seconds after scan start. |
| 22 CANCEL_SCAN | Discard an unconfirmed list. The radio can finish its current scan. |

Poll through `waiting` and `scanning` to `ready`. An empty array at that point means no candidates. After CHOOSE follow the same ID through `queued` and `pairing`. Only `saved` confirms success. Handle `failed`, `save_error`, `scan_error` and `idle` separately. A prior camera's ready status cannot confirm the replacement.

RESET saves the job before replying. Clients read `reset_pending` in INFO, issue REBOOT and verify completion. On startup, the module applies the reset before loading settings or starting BLE. It clears the job only after all storage commits succeed. A factory reset removes Wi-Fi credentials, so reconnect over USB to verify the result.

```powershell
.\tools\test-management.ps1
.\tools\test-betaflight.ps1
.\tools\test-gopro.ps1
```

Management tests compile the **actual receiver/state machine** against Windows NVS/OTA fault-injection stubs; native SHA-256 checks use Windows BCrypt. They cover corrupted/random framing, exact replays, settings persistence/failure, concurrent-client rejection, incorrect offset/board/size, hash/write/image-validation/boot-selection failures, cancellation and session expiry. Python tests exercise actual host framing, packages, lost-ACK retransmission, update/reboot verification, cancellation and UART selection. The stubs do not simulate physical Flash/bootloader behavior or BLE.

See [verification results](verification-status.md) and the [hardware checklist](user-journey.md#7-hardware-acceptance-checklist).

## References

[Betaflight serial configuration](https://betaflight.com/docs/wiki/guides/current/Serial) · [ESP-IDF OTA](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-reference/system/ota.html)
