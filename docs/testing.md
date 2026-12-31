# Flight tests

Use the [acceptance checklist](user-journey.md#7-hardware-acceptance-checklist) to select bench scenarios. Remove propellers before bench work. Record the exact build and test setup in [Flight verification](verification-status.md). Separate software, bench and flight results. Mark untested combinations explicitly.

## Choose the checks

| Change | Checks |
| --- | --- |
| Flight firmware | Run affected [board builds](build-and-flash.md#board-builds-and-first-usb-installation) and [host tests](build-and-flash.md#host-tests). The `all` suite in [test-all.ps1](../tools/test-all.ps1) runs native Flight tests and `test_manager.py`. Run GUI and web tests separately. |
| Shared camera behavior | Check both Flight and [Remote](remote.md#build-from-source). Exercise the affected adapters on each product. |
| Configurator | Run [Node and simulated browser checks](../tools/web-configurator/README.md#run-the-software-tests), then the affected [physical scenarios](#configurator). |
| Release catalog or installer | Follow the [staged site checks](../tools/web-installer/README.md) with the selected packages. |

## Recording

Use a bench setup with propellers removed. Record the board, camera firmware, FC, Betaflight version, recording mode and build fingerprint. Use a separate result for every combination. A command acknowledgement or OSD message alone cannot prove a file is playable.

### Pairing and control

| Action | Expected result |
| --- | --- |
| Pair with two similar cameras nearby | Only the selected camera accepts control. Cancel or reject a replacement and check the saved target after restart. |
| With two saved Action 2 cameras, finish saving, switch off the current camera and wake the other | Confirm the intended camera reaches standby. Restart the board and check which camera reconnects. |
| Restart the module and camera separately ten times each | The saved target reconnects. Unknown status prevents shutter requests until the camera reports a valid state. |
| Run 20 BOOT and 20 USER start/stop cycles | Each valid transition sends one command. Check the camera, OSD, display or LED. Wait for saving and play each clip. |
| Start with USER already active | No unintended start. Hold USER inactive for 200 ms before the next start. |
| Test ARM and Combi with 0, 5 and 30 second stop delays | Verify each start and stop setting separately. Rearming cancels the countdown. A manual BOOT stop takes effect immediately. |
| Try Button and Off | Each momentary press toggles once in Button. Off disables FC automation while retaining monitoring and manual controls. |
| Stop directly on the camera | The display follows actual camera feedback. Check the [automatic retry rules](camera-settings.md#check-a-missed-recording-or-stop) when armed. |

### Faults and recovery

- Interrupt Bluetooth while recording. Link loss alone must not stop the camera. Restore the link and check the active clip before giving another command.
- Interrupt UART and receiver input separately. Verify controlled recovery after signal loss or failsafe. Check the camera directly if the FC retains old OSD text.
- Restart during a stop countdown. An unresolved stop becomes a [reminder](camera-settings.md#changing-batteries). A saved request alone must not stop another clip.
- Try photo mode, saving, low battery and full storage. Check warning priority, stale readings, start restrictions and the ability to stop an active clip.
- Leave the camera idle for ten minutes, then make a long recording. Check telemetry, memory use, stop confirmation, saving and playback.

[Flight results](verification-status.md) · [Action 2](action2.md) · [GoPro](gopro.md) · [Osmo Nano](osmo-nano.md) · [Remote bench checklist](remote-bringup.zh-TW.md)

## Controls and indicators

1. Verify USER1 and two-line OSD defaults. Change the settings, save and check them after a full power cycle. Compare C3 LED brightness at 5%, 25% and 100%.
2. Switch from two to four lines and back. Check warning priority, line clearing and missing values. Compare readings with the camera in video, photo and slow motion.
3. Cross warning thresholds in both directions. Include a valid 0% battery reading and a disconnect.
4. Enable Link Pause in standby. Confirm BLE stays off and the OSD clears across restarts. Resume through the manager and BOOT separately. Check the saved camera and switch position before recording.

## Configurator

| Action | Expected result |
| --- | --- |
| Enable MSP on two UARTs and choose the one wired to QuadREC | A blank selection cannot open the USB picker. Only the selected UART is checked for 115200 before passthrough. |
| Turn on Expert mode with the FC disconnected and QuadREC running | UART1–10 disappear. The adapter opens at 115200 without CLI commands. Verify a saved setting and a matching update after restart. |
| Cancel a direct USB–TTL connection while it retries | Progress stops and the adapter can be selected again. |
| Request a setting change during a status refresh | The action waits for the read to finish. Check the saved value after reconnecting. |
| Choose Refresh status during an automatic read | One read completes, the latest readings appear and drafts stay intact. A later refresh reads the device again. |
| Reopen the hotspot page while another session is active | A session conflict explains the Wi-Fi wait. Close the old page, allow the session to expire and reconnect. |
| Connect a recognized prerelease with a matching stable update in the hosted catalog | Check that the stable update is offered for the correct board. |
| Choose Flash blank board and select the printed model | Download pins match the model. A wrong chip or flash size blocks installation. Cancel releases the adapter without writing flash. |
| Install on each spare board and restart on the setup pins | Confirm four verified writes, then check the reported model and version through the direct connection. Test C3-Zero and QuadREC Mini C3 separately. |
| Change the USER assignment, then start and stop a test clip over USB | Each action waits for confirmation. The camera saves one playable clip. The draft survives and no restart occurs. |
| Choose Undo changes in Recording | The saved USER assignment returns. The OSD draft stays intact. |
| Open Recording over Wi-Fi or with older firmware | The test button is disabled with an explanation. |
| Edit settings, change pages and refresh status | Unsaved drafts survive. Saving one section leaves unrelated drafts alone. |
| Edit Recording and OSD, then choose Disconnect and cancel | Both drafts and the connection remain. Revert the edits and check that Disconnect no longer prompts. |
| Reserve USER2 for GoPro HiLight, switch to Action 2 and choose USER2 for recording | The conflict appears before saving. Choose another USER to clear it. |
| Change the camera protocol | Only applicable controls appear after restart. Link Pause explains why pairing is blocked. |
| Pick one of two cameras, then cancel or deny pairing | The saved camera remains selected. A failed save is reported. Verify the target again after a cold boot. |
| Edit an OSD template | Preview labels simulated data, clips to 16 characters and reports unavailable fields. Compare live rendering on a camera. |
| Save an OSD edit, then edit and revert the same field | The success message clears on edit. Once the active and saved values match the form, saving is disabled. |
| Disconnect USB with an idle Betaflight preview open | The old status and confirmation clear. Apply stays disabled until a fresh read, changed preview and confirmation. |
| Preview unchanged Betaflight positions | No FC write or EEPROM save. A changed layout requires explicit approval and readback. |
| Lose USB or leave Wi-Fi during an operation | A pending request cannot appear successful without readback. Reconnect and verify before retrying. |
| Open the offline ZIP or the module hotspot without internet | The local interface loads. Betaflight AUX and OSD setup stays on desktop USB. |

The [form policy](../tools/web-configurator/setup.mjs) decides which controls apply. The [browser application](../tools/web-configurator/app.mjs) manages drafts and connection state. The [firmware receiver](../main/management/management.c) checks each request again.

## Updates and recovery

Record the board, firmware fingerprint, flight controller, Betaflight version, UART, host and transfer mode. Remove the propellers, disarm the FC and stop recording. Use a dedicated recovery bench for interruption tests. Back up settings and verify access to the correct recovery image first.

### Automated checks

- [Management tests](../tests/management_test.c) simulate storage and OTA operations. Check fragmented frames, CRC errors, duplicate requests, incorrect offsets, write failures and session expiry.
- [Web protocol tests](../tests/test_web_configurator.mjs) cover speed negotiation, compressed blocks, cancellation, lost replies, boot fingerprints and slot verification.
- [Release tests](../tests/test_release_selection.py) cover independent Flight and Remote releases. Verify both Mini C3 filename conventions and block missing or mismatched packages. The [installer tests](../tests/test_online.mjs) check USB board selection.

### Bench checks

| Action | Expected result |
| --- | --- |
| Update through FC USB twice | Both slots boot in turn. Each verified version and ELF fingerprint matches its package. Saved settings and camera targets remain available. |
| Reinstall a matching QuadREC Mini C3 build | The slot changes. The application fingerprint stays the same. A failed restart cannot report success. |
| Compare standard and negotiated USB transfers | MSP remains at 115200. Record actual speed, compression and elapsed time through reboot verification. |
| Cancel before commit or disconnect during transfer | The active slot stays selected. A fresh attempt starts from the beginning. |
| Lose the final response | Reconnect and read the running image and slot before deciding whether a retry is needed. |
| Interrupt first startup before confirmation | A previously valid image boots if available. Record the boot log and verification status. |
| Exit passthrough and power-cycle the FC | MSP resumes. Verify the radio switch, OSD, camera status and playback of a new test clip. |

[Recorded results](verification-status.md) · [Protocol and timing](passthrough.md#usb-update-baseline-from-156) · [Web Serial](https://developer.chrome.com/docs/capabilities/serial)

## Flight observations

Log flight results separately for the tested board, camera, FC and firmware. Compare the observed switch transitions and OSD with the saved clips after landing. Record any missed or unexpected start, stop or warning.
