# QuadREC documentation

Check the [Flight version](../version.txt) and [Remote version](../apps/remote/version.txt) for source builds. The [release catalog](../config/releases.json) selects firmware for the website. Verify the [deployed configurator revision](../tools/web-installer/README.md) separately.

## Flight

| Task | Guide |
| --- | --- |
| Set up a board | [First installation](../README.md#first-installation) · [Firmware downloads](build-and-flash.md#release-packages) · [Wiring](betaflight-setup.md#default-wiring) |
| Pair and record | [Step-by-step guide](user-journey.md) · [Action 2](action2.md) · [DJI R SDK](camera-settings.md#wake-results-and-status-recovery) · [Osmo Nano](osmo-nano.md) · [GoPro](gopro.md) |
| Configure controls | [Betaflight AUX and OSD](betaflight-setup.md) · [Recording modes and Link Pause](camera-settings.md) · [C3-Zero indicators](esp32-c3-zero.md) |
| Update or troubleshoot | [Web configurator](../tools/web-configurator/README.md) · [Python manager](passthrough.md#open-the-python-manager) · [Recovery](user-journey.md#6-recover-connections-and-maintain-the-module) |
| Check test coverage | [Open checks and results](verification-status.md) · [Test procedures](testing.md) · [Bench checklist](user-journey.md#7-hardware-acceptance-checklist) |

## Remote

[Windows simulator and S3 build](remote.md) · [Simulator controls](../apps/remote/simulator/README-zh-TW.txt) · [First-board checklist](remote-bringup.zh-TW.md)

## Development

Use requirements for expected behavior, architecture for implementation decisions, and verification for evidence and open questions. Local research, captures and files under `output/` describe individual experiments. Check their build and date before applying a conclusion to a release.

| Area | Design and checks |
| --- | --- |
| Flight firmware | [Requirements](requirements.md) · [Module responsibilities](architecture.md#module-responsibilities) · [Board builds](build-and-flash.md#board-builds-and-first-usb-installation) · [Host tests](build-and-flash.md#host-tests) |
| Shared camera code | [Dependency rules](architecture.md#dependency-rules) · [Adding a camera](architecture.md#adding-a-camera) · [Recording tests](testing.md#recording) |
| Remote | [Task ownership](architecture.md#remote-design) · [Build](remote.md#build-from-source) · [Verification](remote.md#software-verification) |
| Configurator and updates | [Software tests](../tools/web-configurator/README.md#run-the-software-tests) · [Configurator checks](testing.md#configurator) · [Update design](passthrough.md#board-and-package-identity) · [Update tests](testing.md#updates-and-recovery) |
| Releases | [Website and release selection](../tools/web-installer/README.md) · [Changelog](../CHANGELOG.md) · [Third-party notices](../THIRD_PARTY_NOTICES.md) |
