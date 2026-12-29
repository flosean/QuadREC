# Changelog

## In development

- QuadREC Remote adds a handheld ESP32-S3 controller and a Windows simulator. [Hardware verification](docs/remote-bringup.zh-TW.md) is pending.
- Flight and Remote share camera protocols. [Separate release selections](config/releases.json) keep the public installer on the approved Flight build.

## [Flight 1.5.6](https://github.com/flosean/QuadREC/releases/tag/v1.5.6) · 2026-12-29

- The web configurator compresses USB updates and negotiates up to 921600 baud. Betaflight MSP stays at 115200.
- The configurator reports transfer mode and elapsed time. A same-build reinstall verifies that the active boot slot changed.
- Mini R5 uses the Mini R4 firmware ID and an OTA-only package. The brightness setting controls both LEDs.

[Downloads](docs/build-and-flash.md#release-packages) · [Verification results](docs/verification-status.md)
