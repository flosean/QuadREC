# QuadREC Remote engineering images

Target the Waveshare ESP32-S3-Touch-AMOLED-2.16 with 16 MiB flash and 8 MiB Octal PSRAM. This is a development build. Its screen, buttons, battery circuit, radio timing, USB recovery and rollback still need testing on the purchased revision.

Before writing anything, check the printed board name, USB data connection, chip and installed flash size. ESP32-S3 identification alone cannot identify the board. Preserve the factory image and any data you need before replacing the firmware. Keep the original supplier's recovery package available. The Flight installer and the C3 and C6 images target other devices.

The USB package contains the exact ESP-IDF `flash_args`, bootloader, partition table, initial OTA data and application from one build. Initial OTA data resets the boot selection. Use the complete set together only for an initial install or recovery after verifying the board. An update package contains just a manifest and an application. This engineering build has no field update receiver.

For a recovery rehearsal, identify BOOT (GPIO0) and reset (CHIP_PU) from the [Waveshare board documentation](https://docs.waveshare.net/ESP32-S3-Touch-AMOLED-2.16/). Once those controls have been confirmed on your revision, hold BOOT while resetting the chip, then release BOOT. Confirm ROM download mode and chip identity before doing any write. If the enclosure lacks a verified reset control, check the schematic and vendor procedure first. GPIO18 is the proposed REC input. PWR stays with the power manager. See [Espressif's ESP32-S3 boot mode selection](https://docs.espressif.com/projects/esptool/en/latest/esp32s3/advanced-topics/boot-mode-selection.html).

In the app, use the local hardware test page to check nine touch points and the REC counter before connecting a camera. A camera can be recording even if a wireless link is lost. Check the camera directly whenever the state is uncertain.
