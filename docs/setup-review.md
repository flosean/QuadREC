# Configurator regression checklist

Use the [browser tests](../tools/web-configurator/README.md#run-the-software-tests) for repeatable checks. Run physical USB, Wi-Fi and camera checks separately. Record results in [verification status](verification-status.md).

| Action | Expected result |
| --- | --- |
| Enter a UART number, then connect | The selected FC port is checked before passthrough. An invalid selection leaves the field editable. |
| Edit settings, change pages and refresh status | Unsaved drafts survive. Saving one section leaves unrelated drafts alone. |
| Change the camera protocol | Only applicable controls appear after restart. Link Pause explains why pairing is blocked. |
| Pick one of two cameras, then cancel or deny pairing | The saved camera remains selected. A failed save is reported. Verify the target again after a cold boot. |
| Edit an OSD template | Preview labels simulated data, clips to 16 characters and reports unavailable fields. Compare live rendering on a camera. |
| Preview unchanged Betaflight positions | No FC write or EEPROM save. A changed layout requires explicit approval and readback. |
| Lose USB or leave Wi-Fi during an operation | A pending request cannot appear successful without readback. Reconnect and verify before retrying. |
| Open the offline ZIP or the module hotspot without internet | The local interface loads. Betaflight AUX and OSD setup stays on desktop USB. |

The [form policy](../tools/web-configurator/setup.mjs) decides which controls apply. The [browser application](../tools/web-configurator/app.mjs) manages drafts and connection state. The [firmware receiver](../main/management/management.c) checks each request again.
