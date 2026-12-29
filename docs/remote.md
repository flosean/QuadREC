# QuadREC Remote

Engineering build **0.1.0-dev** for the Waveshare ESP32-S3-Touch-AMOLED-2.16. The Windows simulator runs the same 480 × 480 LVGL screens, touch logic, REC controller and camera list as the handheld. All S3 hardware and camera combinations still require [bench acceptance](remote-bringup.zh-TW.md).

## Try the simulator

Run `QuadREC-Remote.exe` from the unzipped Windows x64 package. The first three simulated cameras are Action 2, GoPro (安全帽) and Osmo (車把). The simulator only retains changes during that process. See the [Traditional Chinese walkthrough](../apps/remote/simulator/README-zh-TW.txt).

| Control | What to expect |
| --- | --- |
| Space or the red REC key | Request a new clip or stop the active one. Releasing and pressing again starts a separate file after saving. The breathing frame requires fresh recording status. |
| 換相機 | Switch the active peer, manage a camera, add one or open 本機設定. The list holds five peers. |
| N, then 新增相機 | Start empty. Choose Action 2 for simulated DJI 7A21 or 2F49, Osmo Action / 360 for 0354. GoPro and Nano go directly to pairing. |
| R | Reboot the simulation with the last saved list. An unverified target never replaces the last successful camera. |
| S, C, D | Toggle screen sleep, operate the simulated camera shutter, or drop the link. |
| F, P | Toggle full storage or switch photo/video standby. |
| 相機設定 | Inspect the selected camera. Try the simulated settings on 安全帽 or 車把 and compare with Action 2. |

The hardware test page consumes REC locally and checks nine touch targets. Touching a sleeping screen only wakes it. From a sleeping home screen REC still controls the verified camera. From a sleeping menu the first press returns to the active camera. The touch lock leaves physical REC available on the home screen.

## What is implemented

| Family | S3 development path | Limits before hardware validation |
| --- | --- | --- |
| DJI Action 2 | Selected peer, approval, status, start/stop, storage and format when reported. Optional photo-to-video transition per camera. | Check approval, file creation, save completion, reconnect during recording and unknown duration. |
| DJI R SDK | Explicit family choice for generic DJI advertisements, approval, version check, 2 Hz subscription, periodic status, start/stop and in-place pairing retry. | Verify each model, notification size, characteristic properties, QS transitions and 360 format reports. |
| DJI Osmo Nano | Separate local identity, pairing code, paced DUML session, status and video requests. | Experimental. Check dock, connection approval and reconnect on the actual unit. |
| GoPro | Selected GATT connection, security events, status and format queries, shutter, keepalive and final status check before switching. | Validate bonding, supported query set and behavior across models and firmware versions. |

The Windows sample presets, FPS, stabilization and Osmo mode choices exercise selection and readback. The S3 transport rejects generic setting writes until actual camera capabilities and readback have been verified. The Action 2 auto-video preference is a separate per-camera setting. Wake from camera power-off and multi-camera simultaneous control are outside this build.

### Data and connection ownership

- [Flight](../main) stays at the repository root. [Remote](../apps/remote) has an independent ESP-IDF project, lockfile and version. Both use [quadrec_camera](../components/quadrec_camera) and [dji_camera_sdk](../components/dji_camera_sdk). See [architecture](architecture.md).
- One active peer is identified by protocol, address and address type. Short display labels are cosmetic. A fresh authenticated or approved session and a recognized state are required to remember a camera. No name or signal strength can redirect REC.
- Commands carry a link generation, request number and creation time. The worker rejects stale or duplicate commands. A switch requires the previous callbacks, keepalive and connection to finish. A lost reply never triggers an automatic second shutter.
- The controller stores one versioned camera-list blob in the Remote NVS namespace. A bad blob leaves the existing data untouched. Removing a list entry does not erase other credentials or reset Bluetooth bonds. A recovery restart skips automatic reconnect once.
- [GPIO18](https://docs.waveshare.net/ESP32-S3-Touch-AMOLED-2.16/) is the proposed active-low REC input. Check Key3 accessibility on the purchased enclosure. BOOT and power retain their board functions. The AXP2101 path only reads battery status. It does not change the charging configuration.

## Build from source

Use an exported ESP-IDF 5.5.5 shell with the ESP32-S3 Xtensa tools installed. The Windows simulator and native tests also need Visual Studio 2022 C/C++ build tools, CMake, Ninja and Python 3.12. Run from the repository root. The first S3 configure resolves the pinned components, including LVGL 9.6.1. [Font assets](../apps/remote/fonts/README.md) are checked in.

```powershell
.\tools\remote.ps1 -Action build
.\tools\remote.ps1 -Action size
.\tools\test-remote.ps1
.\tools\remote-simulator.ps1 -Test
python -B tests/test_remote_timing.py
python -B tests/test_release_selection.py
python -B tests/check_firmware.py --remote build-remote-s3
python -B tools/package_remote_firmware.py
python -B tools/package_remote_sim.py
```

For a simulator-only build run `.\tools\remote.ps1 -Action reconfigure` once before the simulator command. On other ESP-IDF hosts, build the S3 from the repository root with `idf.py -C apps/remote -B "$PWD/build-remote-s3" -DIDF_TARGET=esp32s3 -DSDKCONFIG="$PWD/build-remote-s3/sdkconfig" build`. Keep the Flight build directories and configurations separate.

| Output | Contents |
| --- | --- |
| `build-remote-sim/` | Windows viewer and BMP captures from the headless scenario. The viewer itself requires no SDK installation. |
| `output/QuadREC-Remote-0.1.0-dev-win64.zip` | Simulator, walkthrough, licenses and checksums. Packaging starts the exact extracted EXE in test mode. |
| `build-remote-s3/` | S3 image, ELF, IDF metadata, bootloader and partition table. |
| `build-remote-packages/0.1.0-dev/` | Internal USB, application update and notices archives with SHA-256 sums. See [installation limits](../apps/remote/INSTALL.md). |

The S3 uses a 16 MiB flash layout with two 0x7f0000 application slots. An application pending verification requires a working first display transfer, storage, BLE and a controller task. The image includes startup rollback checks. There is **no field update receiver**. USB recovery and actual rollback remain untested. The [site release pins](../config/releases.json) keep Remote disabled until hardware acceptance. Publishing a Remote release is a separate operation.

## Software verification

Integration with Flight 1.5.6 preserved all three entries in the [Flight catalog](../config/releases.json). C3-Zero and C6-LCD have USB and OTA packages. Mini R5 retains its Mini R4 application identity and OTA-only package. All 88 web tests and seven release-selection tests passed. All 33 staged files matched the previous 1.5.6 site after normalizing text line endings. The firmware files and ZIPs matched byte for byte.

The earlier camera extraction checks on 2026-12-29 used Flight 1.5.5 commit `20413a1` as the baseline. The comparison uses the same ESP-IDF 5.5.5 toolchain and board profiles. All four partition-table hashes matched their baselines.

The software at `5c240cf` also built from a fresh Git export with no generated project files. Both Windows builds produced the same 22 BMP captures. Each S3 build passed its own package and ELF checks. The workspace application was 1,369,808 bytes and the clean export was 1,369,824 bytes. Record the checksum of the exact image used for any hardware run.

| Flight profile | Baseline app bytes | Shared build app bytes | Static RAM change |
| --- | ---: | ---: | ---: |
| C3-Zero | 1,660,848 | 1,660,560 | +16 B DRAM |
| C6-LCD | 2,130,112 | 2,129,808 | 0 B DIRAM |
| C3 Mini R1 | 1,660,880 | 1,660,592 | +16 B DRAM |
| C3 Mini R4 | 1,657,248 | 1,656,960 | +16 B DRAM |

- Flight passed 22 native test programs, 47 manager tests, one GUI test and 83 web checks. All 32 files in the offline Flight site matched the pre-change build byte for byte. Five release-selection tests cover independent upgrades, rollbacks, checksums, metadata and cross-product rejection.
- Remote passed seven native programs including 26 normal and pending boot scenarios. The worker used a mock radio for 20 Action 2 start/stop cycles and ten round trips each for two Action 2 cameras, Action 2/GoPro, Action 2/Nano and R SDK/GoPro. The tests inject stale events, missing replies, late shutters, failed writes and cancellation. No physical clips were created.
- The Windows executable runs an additional LVGL interaction scenario. The log reader has three tests using synthetic timestamps. Touch alignment, key polarity, battery reporting, BLE timing, file integrity, power use and recovery still need real devices.

## Bench logging

Capture the full USB Serial/JTAG console log locally, then run `python -B tools/remote_timing.py path/to/log.txt`. The reader has no serial access. It groups events by boot, connection generation and request. It outputs timing summaries and a whitelist of link resource counters. Keep raw logs private.

| Metric | Meaning |
| --- | --- |
| queued | First sampled key edge to the debounced request. |
| dispatch, returned | Edge to worker dispatch and return from the adapter. A successful return alone cannot confirm recording. |
| screen | Edge to the completed panel transfer for the first scene with that request. The engineering target is p95 ≤ 100 ms. Confirm optical response separately. |
| confirmed | Edge to a matching, settled camera report after the command. For STOP this can include saving. |
| links | Open-to-ready latency, task count, internal heap and minimum, BLE stack headroom, NVS free entries and bond count at close. |

Compare starts and stops separately. Incomplete traces, a missing panel transfer or failed command require investigation. The summary cannot prove that the recorded video is playable. Use the [first-board checklist](remote-bringup.zh-TW.md) for the physical run.
