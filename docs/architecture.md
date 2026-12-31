# Architecture

## Product boundaries

The root project builds QuadREC Flight. Its four ESP32-C3/C6 board profiles keep the original product IDs, management protocol and flash layouts. The separate ESP32-S3 Remote project lives under `apps/remote`.

[`components/quadrec_camera`](../components/quadrec_camera) contains the common data types, recording results, telemetry, Action 2 and Nano sessions, DUML framing, DJI R SDK adapter and GoPro codec, session and GATT discovery. Application code supplies policy such as warning thresholds and automatic video mode. This component has no dependency on either display, Betaflight or the management server.

## Remote design

[QuadREC Remote](remote.md) builds from [apps/remote](../apps/remote). Its S3 target defines `QUADREC_SELECTED_LINK` for its application and both camera components. Flight retains its own adapter selection and reconnect policy. Each project owns its version, board settings, partition layout, dependency lock and build directory.

- The control task owns the camera list, touch gestures, REC intent and active session. It sends immutable requests to a BLE worker. A single Bluedroid client routes events for the selected peer. The link must drain before another peer can open.
- The display task owns LVGL and I²C. It presents complete scene snapshots and sends touch coordinates tagged with the displayed revision. The physical REC path can run while the display is asleep.
- The native simulator uses the same control state, input, scene, LVGL renderer and fonts. Its peer list, camera settings, time and radio events come from [simulation.c](../apps/remote/simulator/simulation.c).
- Separate [release selections](../config/releases.json) allow Remote development without changing the Flight catalog. See the [installer guide](../tools/web-installer/README.md) for publication and rollback.

## Flight design

The application uses one shared camera control interface and separate protocol adapters. Each board image contains all adapters. NVS selects Action 2 (default), DJI R SDK, GoPro or Osmo Nano at startup. Only the selected adapter initializes BLE. Switching requires an ESP restart.

```text
app_main
  platform/display -> Waveshare LCD component -> LVGL
  platform/boot_button -> camera requests, pairing, ground Wi-Fi
  management -> NVS settings, reset, OTA, serial and Wi-Fi maintenance
  ui/dashboard -> camera_controller_state
  camera/camera_controller -> recording_feedback, camera_telemetry
    camera/dji/dji_rs_sdk -> DJI public R SDK component
    camera/dji/dji_action2 -> model-specific payloads, NVS, keepalive
    camera/dji/dji_nano -> Nano-specific session, control and telemetry
    camera/dji/dji_duml -> bounded legacy framing/CRC shared by Action 2 and Nano
    camera/gopro/gopro -> Open GoPro BLE, bonding, NVS, keepalive
    camera/gopro/gopro_protocol -> packet assembly and status parsing
  betaflight
    msp_v2 -> framing and CRC8-DVB-S2
    osd_messages -> MSP2_SET_TEXT / Custom Message
    bf_control -> mode mapping, switch policy, actual camera OSD
    bf_bridge -> UART1 request/reply, polling, ACK cache
```

## Module responsibilities

### Board builds

The [build wrapper](../tools/passthrough.ps1) exposes three profiles. Use separate build directories and sdkconfig files to keep board settings and OTA identities aligned. See [build commands](build-and-flash.md#board-builds-and-first-usb-installation).

| Profile | Board | Hardware or image detail |
| --- | --- | --- |
| `c3` | C3-Zero | GPIO10 RGB via RMT |
| `c6` | C6-LCD-1.47 | LVGL dashboard with context-sensitive BOOT hints |
| `mini-c3` | QuadREC Mini C3 | Dual LEDs, OTA ID `rotorrec_c3_mini_r4` |

[Root CMake](../CMakeLists.txt) also retains the separate Mini R1 profile. It has no standard wrapper option or current [release package](build-and-flash.md#release-packages). The dual-LED Mini C3 keeps the same application ID across compatible PCB revisions because installed modules compare it during OTA. Chip and flash capacity alone cannot distinguish the Mini C3 from C3-Zero.

C3 builds exclude display dependencies. The C3-Zero wrapper delegates to the `c3` profile. UART1 runs at 115200 with board-specific pins.

### `main/camera/camera_controller.*`

- Provides pairing, recording-button, explicit recording-request, and state-query interfaces.
- Uses the explicitly selected DJI protocol without probing the other handshake.
- Action 2 uses all 48 factory MAC bits plus a fixed decimal offset for the 15-digit remote identity. The codec fixture is unchanged. The four-digit approval code is separate.
- Flight stores up to five Action 2 address/type pairs in one versioned NVS blob (`camlink/a2_list_v1`). A legacy single profile migrates when the camera accepts the session. BOOT, picker and alternate selections require a fresh camera report. Reconnecting to the current profile does not rewrite storage.
- The ground reconnect worker observes all eligible saved peers in the same one-second scan. A primary match ends the scan immediately, even after empty scans during camera startup. Only a completed scan with no primary or address type conflict can select the most recent saved alternate. An unverified alternate yields to others on the next scan. The worker checks ground and stop state before switching, then invalidates the old command sequence on a verified switch.
- Before a serial restart, an active Action 2 session closes its BLE link so the camera can advertise again. A failed picker connection gets one retry with the same address and address type after the BLE attempt ends. The retry precedes protocol approval.
- A pinned Action 2 scan uses the full scan window during the first minute after power-up until the first BLE connection. After that the window narrows after repeated misses. Cancel an unanswered connection request after 3.5 seconds including scanning.
- A saved primary requests a 12.5–25 ms initial interval. Flight leaves subsequent interval changes to the Bluetooth stack and camera. Picker and alternate first attempts retain their 10–15 ms preference.
- On the first link, allow 3.2 seconds for discovery. If discovery or MTU negotiation has completed, allow up to 4.5 seconds total for both required characteristic handles. Empty scans do not consume the first attempt. Retries allow 12.5–25 ms and 30 seconds for discovery. Approval has a separate deadline.
- Flight omits diagnostic characteristic reads on automatic reconnection to the saved primary Action 2. It still discovers the handles, subscribes to notifications, performs the identity exchange and waits for fresh camera status before reporting standby.
- Flight can request an early close from the Action 2 keepalive task after six unanswered status polls and three heartbeat probes in confirmed ground standby. All incoming notifications reset the silence window. The worker checks flight and command state throughout, then checks the durable STOP intent and rechecks incoming activity before closing. The disconnect callback still owns reconnection. Remote and the other camera adapters retain their existing logic.
- Keeps DJI SDK calls and BLE globals out of UI code.
- GoPro and Nano each have a dedicated worker. Action 2 and R SDK initialize only their own selected session and callbacks.
- The controller, BOOT, Betaflight and dashboard use `camera_can_request_recording` for basic readiness. Each adapter still enforces its own mode and command guards. The dashboard and OSD share the same alert priority.

### `main/camera/gopro/gopro.c` and [GoPro protocol](../components/quadrec_camera/camera/gopro/gopro_protocol.c)

- Uses ESP-IDF Bluedroid directly; no DJI transport or pairing frames are reused.
- BLE callbacks copy events into a bounded queue. A single worker owns discovery, subscriptions, ordered request/response transactions, polling and reconnection. Queue overflow invalidates the session.
- Uses the official service/characteristic UUIDs, BLE bonding, hardware-readiness query, API-version query, third-party identification and protobuf pairing completion.
- The worker accepts replies only from the active connection and characteristic. It uses one bounded reassembly buffer for sequential requests and validates complete status TLVs before publishing a snapshot under a lock.
- The shutter request is nonblocking to BOOT/Betaflight. It is sent once, with acknowledgement and subsequent actual-state confirmation. A timeout reconnects instead of blindly retrying.
- Selects [one-byte or two-byte IDs](gopro.md#automatic-id-width-selection) from camera capabilities. The GENERAL group requires an explicit video, looping or slo-mo flatmode. Stale status blocks the shutter.
- The [GoPro adapter](../main/camera/gopro/gopro.c) keeps the saved address and bond during BOOT discovery so a failed replacement leaves the original camera available. It saves a replacement only after receiving camera status. Normal reconnection restores notifications.

### `components/quadrec_camera/camera/dji/dji_rs_sdk.*`

- Wraps public R SDK pairing, status subscription and recording control. Remembered connections use verify_mode=0. Flight waits for confirmation in the command worker. Remote passes periodic 1D02 reports to the control task after approval, version check and subscription.
- Unknown/photo/pre-record/playback states block shutter requests. Snapshot freshness and recording validity are separate, so valid battery telemetry remains available.
- BLE disconnect callbacks only invalidate the session. The controller worker reconnects saved targets and repeats protocol setup; failed approval/setup requires manual pairing. BOOT and USER share the asynchronous recording request.
- Converts DJI enums and frames to the shared `camera_snapshot_t`.
- A stale R SDK snapshot puts the public camera state into Waiting for status. The worker [retries the subscription](camera-settings.md#wake-results-and-status-recovery) under the same command and picker locks used by pairing. It checks the saved address and type before touching the radio. Subscription writes never count as fresh reports.
- Does not process Action 2 legacy frames.

### `components/quadrec_camera/camera/dji/dji_action2.*`

- Owns legacy pairing, session wake, keepalive, recording control, and acknowledgement frames.
- Action 2 selects remote sender `53` for a matching `07/19` response with the five bytes `00 FF xx yy 00`, where `xx yy` are two ASCII letters. Both `US` and `TW` have been observed. There is no country list. Missing or malformed replies retain sender `02`.
- Saves and restores the NVS profile.
- Handles notifications and recording command confirmation.
- Uses `02/70` to confirm recording. The [Action 2 status decoder](../components/quadrec_camera/camera/dji/dji_action2_status.c) checks reply sequence and freshness for mode, video format and storage. Battery readings come from `0D/02`.

### `main/camera/dji/dji_nano.*` and [Nano session](../components/quadrec_camera/camera/dji/nano_session.c)

- The [Flight worker](osmo-nano.md) owns discovery, persistent identity and recovery. The shared session handles explicit approval, paced DUML writes, keepalive and reassembly of FFF4 notifications. Remote supplies its own worker and identity store.
- A fresh, connected 02/80 push matching normal video enables control. The adapter uses a separate NVS identifier and saves the peer after approval and a full status push. The worker rechecks the requested target before writing.

### `main/betaflight/*`

- `msp_v2`: framing, stream parsing, length checks, and CRC.
- `osd_messages`: four Custom Message payloads and the 16-byte limit.
- `bf_control`: testable USER mode mapping, debounce and loss-of-link policy, two/four camera OSD lines and low-battery hysteresis. Per-field validity gates extra telemetry. Empty templates skip token expansion. Layout validation and rendering use the same token parser.
- `bf_bridge`: a dedicated UART1 task that validates the FC/API, polls BOXIDS/STATUS, writes volatile OSD text, and handles acknowledgements and timeouts. It depends on the shared controller, not DJI details.
- Non-blocking `request_recording` specifies the desired state and shares command gating with BOOT to avoid blind toggling. Betaflight UART and OSD operation have been confirmed on hardware by the project owner.

### `main/management/*`

- `protocol.c` is a portable, bounded CRC32 framing parser. One session and one request in flight; exact request replays return the cached response without repeating side effects.
- `management.c` owns NVS selection and ESP-IDF OTA transactions. It accepts only a compatible app image, writes the inactive slot, verifies SHA-256 and IDF image validity, then selects it for boot.
- The `bf_bridge` task owns UART1. During [direction detection](betaflight-setup.md#automatic-uart-direction) it releases both outputs, samples weak pulls and discards stale input at route changes. In Auto, ambiguous samples trigger passive listening for a complete CRC-checked management HELLO on one pin at a time. A partial frame extends that window by up to 60 ms. A fixed direction can resolve three stable both-high samples. It is stored separately in `rotorrec/uart_dir` and loaded at boot. After a confirmed direction, polling and disconnected waits service management frames without switching or flushing the input. Active management suppresses MSP and USER control.
- Startup has a 20-second restart guard. After two seconds of main-loop operation, NVS/UART health gates pending-image confirmation. Camera presence is not required.
- Management failure never erases all NVS. DJI SDK initialization returns storage errors rather than silently clearing profiles.
- Flight reports Bluetooth power through `INFO.tx` and `saved_tx` (0 Medium, 1 Low, 2 High). The optional ninth `SET_SETTINGS` byte updates `rotorrec/ble_tx`. Four- and eight-byte writes preserve it. The Flight controller applies it after BLE initialization and before scanning. Readback confirms the configured level only.
- `settings.c` validates both words of `settings_v2`. Older `settings_v1` data inherits control defaults. Current settings are immutable for the boot; committed settings are reported separately until restart. Missing keys retain compile-time USER selection and display defaults. Invalid stored formats block camera startup and leave profiles intact.
- Link Pause skips adapter/BLE initialization, invalidates USER input and blanks owned OSD lines. BOOT only queues resume; the UART task owns the NVS commit and restart. Camera profiles are retained.

### Configuration tools

- The Python CLI and Tk interface validate settings and packages before opening the serial port. A dialog retains the selected device while its action is pending.
- The web configurator shares one protocol implementation across USB and Wi-Fi. The optional INFO fields `profile_save_error` and `camera_busy` report target storage failures and the firmware's maintenance gate. The receiver rechecks that gate when handling a command. A cached page state cannot authorize a write.
- [setup.mjs](../tools/web-configurator/setup.mjs) decides which controls apply to the active adapter, mode and firmware. It also builds the illustrative OSD preview. [app.mjs](../tools/web-configurator/app.mjs) manages the session and separates status refreshes from loading saved settings. Disconnect clears telemetry and credentials except for the explicit Wi-Fi handoff.
- The standalone desktop pages use the same source modules via an import map. [build_configurator.py](../tools/build_configurator.py) collects the dependencies for each page. The ESP serves the main page and its modules directly. The separate Betaflight tool requires desktop USB.
- Betaflight OSD placement uses the same coordinates for preview and overlap checks. Placement on the FC is independent of the four text templates stored on QuadREC. An unchanged preview cannot trigger an EEPROM save.

See the [configurator review checklist](testing.md#configurator) for UI regression checks.

### `components/dji_camera_sdk`

The [local DJI component](../components/dji_camera_sdk/README.md) owns BLE discovery and subscription. It waits for the FFF4 descriptor write before the handshake. Nano also requires FFF5 and its FFF4 enable write. The R SDK path validates frame size and both CRCs, then routes status updates directly. One queue receives the matching command reply and another holds pairing approval, in either arrival order. Disconnect wakes both waiters.

### `components/waveshare_c6_lcd`

The board's ST7789 and LVGL port, including the rotated 34-pixel offset, 320x20 draw buffer, SPI2 initialization, and 40 MHz clock.

## Dependency rules

- UI depends on shared camera types, not `ble.h` or DJI protocol headers.
- Platform code contains no camera protocols.
- Action 2 and R SDK adapters do not include each other.
- Betaflight depends only on shared camera state, used by both DJI and GoPro.
- Shared camera code stays in `components`. Product behavior stays in `main` for Flight and `apps/remote/main` for Remote.

## Adding a camera

Keep new protocol implementations behind the existing connect, explicit recording request and state-query interface. Each Flight board image includes all four adapters. The Flight manager saves the selected protocol in NVS and restarts the ESP. Remote has a separate picker and explicitly selects one saved peer at a time. See [camera settings](camera-settings.md) for Flight controls and [Remote](remote.md) for the handheld test matrix.

## Flight protocol identifiers

The RotorREC to QuadREC rename in 1.5.1 preserved compatibility with installed devices. Keep the device ID, application names, packet framing, Wi-Fi header and NVS keys consistent across firmware and tools so existing settings and update packages remain usable. See [board identities and partition layouts](../tools/firmware_images.py) and the [management protocol](passthrough.md#developer-protocol-and-tests).
