# Changelog

## In development

- QuadREC Remote adds a handheld ESP32-S3 controller and a Windows simulator. [Hardware verification](docs/remote-bringup.zh-TW.md) is pending.
- Flight and Remote share camera protocols. [Separate release selections](config/releases.json) keep the public installer on the approved Flight build.

## [Flight 2.0.4](https://github.com/flosean/QuadREC/releases/tag/v2.0.4) · 2026-12-31

- Recover from USB loss and stalled writes. Betaflight setup clears stale previews on disconnect and stops further writes if a save is interrupted.
- Report Wi-Fi session conflicts immediately, renew an expired token once and avoid duplicate reads when **Refresh status** overlaps an automatic check.
- Warn about unsaved edits before disconnecting. Clear old success messages after edits and flag USER assignments reserved for GoPro HiLight.
- Skip unchanged OSD saves and restarts. Leave untouched hidden lines alone when previewing the two-line Betaflight preset.

## [Flight 2.0.3](https://github.com/flosean/QuadREC/releases/tag/v2.0.3) · 2026-12-31

- Select **QuadREC Mini C3** in the configurator and Expert mode installer for dual-LED Mini boards. Compatible PCB revisions R5, R6 and R7 share one firmware profile.
- Use `QuadREC-2.0.3-mini-c3-update.zip` for Mini updates. The firmware keeps the existing OTA identity so installed modules can update directly. Older releases retain their original filenames.

## [Flight 2.0.2](https://github.com/flosean/QuadREC/releases/tag/v2.0.2) · 2026-12-30

- Choose Low (+3 dBm), Medium (+9 dBm) or High (+15 dBm) under **Recording → Camera link → Bluetooth transmit power**. Save and restart to apply. Upgrades keep the previous +9 dBm default.
- Retry USB–TTL connections when a previous session is still open, with progress and cancellation.
- Keep background status checks from interrupting user actions. Offer stable updates for recognized prerelease builds.

## [Flight 2.0.1](https://github.com/flosean/QuadREC/releases/tag/v2.0.1) · 2026-12-29

- Each module has its own DJI Action 2 remote identity. Approve it on the camera if prompted after upgrading.
- Remember up to five Action 2 cameras and switch between them on the ground. Check the saved list in the configurator.
- Recover from a silent standby connection and retry failed Bluetooth service discovery. Camera startup can still require a retry.
- Use compressed high-speed USB–TTL updates in the offline configurator on supported modules.

[Downloads](docs/build-and-flash.md#release-packages) · [Verification results](docs/verification-status.md)

## [Flight 2.0.0](https://github.com/flosean/QuadREC/releases/tag/v2.0.0) · 2026-12-29

- Choose the wired FC port from UART1–10 even when multiple ports have MSP enabled.
- Start and stop a test clip from Recording over USB. Check camera feedback and undo unsaved recording settings.
- Use Expert mode at the bottom left of Device for direct USB–TTL setup and updates. The hosted installer also supports first installation and recovery with manual board selection.

[Downloads](https://github.com/flosean/QuadREC/releases/tag/v2.0.0) · [Verification results](docs/verification-status.md)

## [Flight 1.5.6](https://github.com/flosean/QuadREC/releases/tag/v1.5.6) · 2026-12-29

- The web configurator compresses USB updates and negotiates up to 921600 baud. Betaflight MSP stays at 115200.
- The configurator reports transfer mode and elapsed time. A same-build reinstall verifies that the active boot slot changed.
- Mini R5 uses the Mini R4 firmware ID and an OTA-only package. The brightness setting controls both LEDs.

[Downloads](https://github.com/flosean/QuadREC/releases/tag/v1.5.6) · [Verification results](docs/verification-status.md)
