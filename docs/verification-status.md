# QuadREC Flight 2.0.1 verification

[Flight download checksums](https://github.com/flosean/QuadREC/releases/download/v2.0.1/SHA256SUMS.txt) · [Bench checklist](user-journey.md#7-hardware-acceptance-checklist) · [Remote verification](remote.md#software-verification)

## Flight 2.0.1

Flight builds cover the Mini R5 (R4 ID), C3-Zero and C6-LCD. Host tests cover profile migration and eviction, identity approval, reconnection, recording guards and switching between cameras. A simulated connection does not verify radio performance.

All seven archives passed checksum and packaging checks. The staged site passed 93 web tests. A Mini R5 updated over USB–TTL from the diagnostic build to 2.0.1 and restarted into the other OTA slot. The running firmware fingerprint, settings, module identity and both saved Action 2 entries matched. This check did not exercise camera control.

Action 2 bench testing during development showed that the first service request can time out even when the camera is already on. The module retries. Check standby on the ground and confirm recording on the camera before takeoff. This release does not include the diagnostic ATT recorder or the experimental fixed connection delay. The full [hardware checklist](user-journey.md#7-hardware-acceptance-checklist), including actual recording, saved clips, flight controller and OSD operation, remains open.

## Flight 2.0.0

The C3-Zero, C6-LCD and Mini R5 builds passed package and embedded web asset checks. The staged release passed 89 web tests, 58 Python tests and the native host suites. Chrome exercised simulated FC USB, Wi-Fi and USB–TTL sessions, including start and stop requests against the host management receiver. Installer tests simulated the serial device and checked all four Mini R5 write ranges.

Physical acceptance is pending. Test USB–TTL installation, cold boot, direct updates, camera start and stop, saved clips and radio control using the [regression checklist](setup-review.md). The hardware observations below predate 2.0.0.

## Earlier hardware observations

### Mini R5 USB updates · 2026-12-29

One Mini R5 prototype with the Mini R4 application ID ran both transfers over UART5 on Betaflight 2026.12.2. The camera was off and Link Pause was enabled.

| Transfer | Elapsed time | Result |
| --- | ---: | --- |
| Python manager at 115200 | 188.817 s | Installed Flight 1.5.6 |
| Compressed JavaScript transfer at 921600 | 22.827 s | Reinstalled the same build and verified the new boot slot |

The second run used Node with a Windows pyserial adapter. The FC was already in variable-rate passthrough. The time includes compression, speed changes, erase, transfer and restart verification. Neither timing includes an FC power cycle.

The 1,663,760-byte image transferred as 950,925 compressed bytes in 102 blocks and 982 frames with two retransmissions. The running slot changed from 1 to 0. Pending verification cleared, the ELF fingerprint and settings matched, and MSP returned after a power cycle with ARM off and no RX loss or failsafe. The [1.5.6 R5 package](https://github.com/flosean/QuadREC/releases/download/v1.5.6/QuadREC-1.5.6-r5-update.zip) contains that application.

These timings describe one setup. Native browser serial timing, other FCs and recovery after physical power loss still need testing.

### Camera and display evidence

The observations below include development builds. Repeat them on the exact board, camera firmware and Flight image you intend to use.

| Area | Observed | Still to verify |
| --- | --- | --- |
| [Action 2](action2.md) on C6 | Pairing, standby, battery, start, stop, saving and reconnection during recording | Repeated cycles, playback, automatic video mode and physical display updates |
| DJI R SDK | Action 4 pairing, recording and settings on a test build | Current behavior on each model, including wake and recovery |
| C3-Zero | USB flash, Action 2 standby and battery, GPIO0/1 in logs | LED colors, button timing and recovery |
| Betaflight | UART and OSD operation reported on real hardware | Each FC, switch assignment, signal loss and stale-text recovery |
| C6 LCD | Orientation, offset and SPI initialization | Physical layout, changing telemetry and warning priority |

**Action 2 recording capacity.** On 2026-12-28 a paired C6 test build received ten BLE `02/71` replies about three seconds apart during 4K60 4:3 recording. Free space changed from 16,990 to 16,627 MB and remaining time from 1,126 to 1,102 seconds. After STOP and saving, the camera returned to standby at 16,623 MB and 1,101 seconds.

**Elapsed time.** BLE diagnostics did not produce a native elapsed counter. After a forced disconnect the camera reconfirmed recording in 12.42 seconds and later stopped successfully. A separate Wi-Fi experiment read native time, but BLE control did not recover alongside Wi-Fi. Flight uses BLE and marks locally estimated elapsed time with `~`. Reconnecting to an active clip leaves elapsed time unknown.

## Earlier software checks

- All 88 web tests passed with the staged Flight 1.5.6 site. The C3 and C6 applications matched between their USB and update packages. The installer excludes Mini R5 from automatic USB detection.
- Chrome tested simulated serial and Wi-Fi devices. Chrome and Edge verified the R5 reinstall flow with a simulated UART5 device.
- The merged source built for C3-Zero, C6-LCD, Mini R1 and the Mini R4/R5 profile. Host tests cover camera sessions, switch logic, OSD, settings and interrupted updates. [Build and test instructions](build-and-flash.md#host-tests)
- [GoPro](gopro.md) and [Osmo Nano](osmo-nano.md) have software coverage only. Pairing, recording, playback and reconnection require physical cameras.

Use the [recording](recording-completion-plan.md) and [update](passthrough-audit.md) checks to record further hardware results. QuadREC Remote has its [own checklist](remote-bringup.zh-TW.md).
