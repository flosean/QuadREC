# QuadREC

Start each task by checking the working tree and using the [task index](docs/README.md) to read only relevant rules and current status. Preserve unrelated edits. Check past findings against current source, tests and observations.

Keep [Flight](version.txt) and [Remote](apps/remote/version.txt) builds and versions separate. Keep UI, Betaflight and management out of shared camera code. Check both products when shared behavior changes.

For bench work remove propellers. Before Flight maintenance, disarm and confirm the camera is idle. Verify board and image before flashing. FC configuration writes require explicit approval and readback.

Run affected checks. Distinguish builds, simulations, bench and flight results. State what remains unverified. Give manual actions with observable results.

## Project knowledge

- After significant work, decisions or milestones, update the relevant guide when project knowledge materially changes. Edit in place, merge duplicates and keep changes minimal.
- Preserve decisions and reasons, active constraints, open tasks and next steps. Flag uncertainty. Record verified results in [Flight verification](docs/verification-status.md) or [Remote verification](docs/remote.md#software-verification).
- Before finishing a task or archiving a conversation, check that project docs contain what the next person needs to continue.
- Avoid parallel knowledge stores. Omit transcripts, step-by-step logs, transient details, secrets and private customer data. Keep release history out of this file.
