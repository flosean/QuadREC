# DJI camera SDK component

QuadREC uses a subset of the DJI Osmo GPS Controller Demo imported on 2026-08-24. The [original notice](LICENSE) retains the MIT text and DJI EULA references. See [third-party notices](../../THIRD_PARTY_NOTICES.md#dji-osmo-gps-controller-demo) for scope.

Compared with [DJI revision 92fe23e5](https://github.com/dji-sdk/Osmo-GPS-Controller-Demo/tree/92fe23e5a749f189593f980a26a105c3bb66aa1c), the four CRC files under `utils/crc` and the license text match. The other twelve imported C and header files have local changes. QuadREC added `ble/nano_scan.h` for Nano discovery.

QuadREC builds the parts used by its three DJI adapters.

- `ble/` handles discovery, saved targets and notification setup. [Shared DJI code](../quadrec_camera/camera/dji) handles DUML framing, Action 2 and the Nano session. The [Flight Nano adapter](../../main/camera/dji/dji_nano.c) connects that session to Flight.
- `protocol/` and `utils/crc/` validate the R SDK frames for pairing, version, recording, status subscription and status reports.
- `data/` separates command replies from camera approval. Each queue holds one message. Replies use fixed-size storage and status callbacks consume their input synchronously.
- `logic/` manages the connection and supported commands. Application-level recording confirmation stays in the R SDK adapter.

Unused GPS, key, mode-switch and demo status APIs have been removed. This subset is maintained with QuadREC. Run `tools/test-all.ps1 -Suite dji` from the project root after changing it.
