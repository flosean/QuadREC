# Configurator regression checklist

Use the [browser tests](../tools/web-configurator/README.md#run-the-software-tests) for repeatable checks. Run physical USB, Wi-Fi and camera checks separately. Record results in [verification status](verification-status.md).

| Action | Expected result |
| --- | --- |
| Enable MSP on two UARTs and choose the one wired to QuadREC | A blank selection cannot open the USB picker. Only the selected UART is checked for 115200 before passthrough. |
| Turn on Expert mode with the FC disconnected and QuadREC running | UART1–10 disappear. The adapter opens at 115200 without CLI commands. Verify a saved setting and a matching update after restart. |
| Choose Flash blank board and select the printed model | Download pins match the model. A wrong chip or flash size blocks installation. Cancel releases the adapter without writing flash. |
| Install on each spare board and restart on the setup pins | Confirm four verified writes, then check the reported model and version through the direct connection. Test C3-Zero and Mini R5 separately. |
| Change the USER assignment, then start and stop a test clip over USB | Each action waits for confirmation. The camera saves one playable clip. The draft survives and no restart occurs. |
| Choose Undo changes in Recording | The saved USER assignment returns. The OSD draft stays intact. |
| Open Recording over Wi-Fi or with older firmware | The test button is disabled with an explanation. |
| Edit settings, change pages and refresh status | Unsaved drafts survive. Saving one section leaves unrelated drafts alone. |
| Change the camera protocol | Only applicable controls appear after restart. Link Pause explains why pairing is blocked. |
| Pick one of two cameras, then cancel or deny pairing | The saved camera remains selected. A failed save is reported. Verify the target again after a cold boot. |
| Edit an OSD template | Preview labels simulated data, clips to 16 characters and reports unavailable fields. Compare live rendering on a camera. |
| Preview unchanged Betaflight positions | No FC write or EEPROM save. A changed layout requires explicit approval and readback. |
| Lose USB or leave Wi-Fi during an operation | A pending request cannot appear successful without readback. Reconnect and verify before retrying. |
| Open the offline ZIP or the module hotspot without internet | The local interface loads. Betaflight AUX and OSD setup stays on desktop USB. |

The [form policy](../tools/web-configurator/setup.mjs) decides which controls apply. The [browser application](../tools/web-configurator/app.mjs) manages drafts and connection state. The [firmware receiver](../main/management/management.c) checks each request again.
