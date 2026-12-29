# Flight update design

The [web configurator](../tools/web-configurator/README.md#update-the-module) and [Python manager](passthrough.md#open-the-python-manager) send an application image through the flight controller’s USB port. Betaflight forwards bytes over the selected UART. The running QuadREC application writes the inactive slot.

## Board and package identity

| Flight profile | Flash | Bytes per app slot | Published packages |
| --- | --- | --- | --- |
| C3-Zero | 4 MiB | `0x1f0000` | USB and update |
| C6-LCD | 8 MiB | `0x3f0000` | USB and update |
| Mini R5 with Mini R4 ID | 4 MiB | `0x1f0000` | Update only |

The [C3](../config/partitions-c3.csv) and [C6](../config/partitions-c6.csv) tables place NVS at `0x9000`, OTA data at `0xf000` and the first app at `0x20000`. A matching chip and capacity cannot distinguish a Mini from a C3-Zero. Validate the application identity too.

## Transaction

1. Confirm a safe maintenance state, board identity, layout and available space. Keep MSP at 115200. Negotiate a higher transfer rate only when the link supports it.
2. Write the inactive slot in order. An exact retransmission must return the same reply without a second write. Reject conflicting offsets or data.
3. Verify the uncompressed image digest and ESP-IDF image structure before selecting the boot slot. If the final reply is lost, check the running application before retrying.
4. A pending application must pass startup checks. Early failure can recover to a previously validated image. Keep ESP32 USB accessible for boot or partition recovery.
5. The host verifies the running version and ELF fingerprint. For a same-build reinstall the web configurator also checks the slot change.

See the [wire protocol](passthrough.md#developer-protocol-and-tests), [image validator](../tools/firmware_images.py) and [recovery tests](passthrough-audit.md).

## References

[Betaflight serial configuration](https://betaflight.com/docs/wiki/guides/current/Serial) · [ESP-IDF OTA](https://docs.espressif.com/projects/esp-idf/en/v5.5/esp32c3/api-reference/system/ota.html)
