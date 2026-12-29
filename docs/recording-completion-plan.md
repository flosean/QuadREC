# Flight recording tests

Use a bench setup with propellers removed. Record the board, camera firmware, FC, Betaflight version, recording mode and build fingerprint. Use a separate result for every combination. A command acknowledgement or OSD message alone cannot prove a file is playable.

## Pairing and control

| Action | Expected result |
| --- | --- |
| Pair with two similar cameras nearby | Only the selected camera accepts control. Cancel or reject a replacement and check the saved target after restart. |
| Restart the module and camera separately ten times each | The saved target reconnects. Unknown status prevents shutter requests until the camera reports a valid state. |
| Run 20 BOOT and 20 USER start/stop cycles | Each valid transition sends one command. Check the camera, OSD, display or LED. Wait for saving and play each clip. |
| Start with USER already active | No unintended start. Hold USER inactive for 200 ms before the next start. |
| Test ARM and Combi with 0, 5 and 30 second stop delays | Verify each start and stop setting separately. Rearming cancels the countdown. A manual BOOT stop takes effect immediately. |
| Try Button and Off | Each momentary press toggles once in Button. Off disables FC automation while retaining monitoring and manual controls. |
| Stop directly on the camera | The display follows actual camera feedback. Check the [automatic retry rules](camera-settings.md#check-a-missed-recording-or-stop) when armed. |

## Faults and recovery

- Interrupt Bluetooth while recording. Link loss alone must not stop the camera. Restore the link and check the active clip before giving another command.
- Interrupt UART and receiver input separately. Verify controlled recovery after signal loss or failsafe. Check the camera directly if the FC retains old OSD text.
- Restart during a stop countdown. An unresolved stop becomes a [reminder](camera-settings.md#changing-batteries). A saved request alone must not stop another clip.
- Try photo mode, saving, low battery and full storage. Check warning priority, stale readings, start restrictions and the ability to stop an active clip.
- Leave the camera idle for ten minutes, then make a long recording. Check telemetry, memory use, stop confirmation, saving and playback.

[Flight results](verification-status.md) · [Action 2](action2.md) · [GoPro](gopro.md) · [Osmo Nano](osmo-nano.md) · [Remote bench checklist](remote-bringup.zh-TW.md)
