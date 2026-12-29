# Hosted firmware installer

[Publish configurator](../../.github/workflows/pages.yml) builds both catalogs from the stable tags in [config/releases.json](../../config/releases.json). A change to this file or the site on main triggers a build. A manual run on main also works. Publishing a GitHub release alone leaves the installed site unchanged.

Upload the USB, update, notices, offline configurator and checksum assets to the Flight draft. From v1.5.6 onward, include `QuadREC-X.Y.Z-r5-update.zip` for Mini R5. It keeps the `rotorrec_c3_mini_r4` application ID and is only available through OTA. USB detection remains limited to C3-Zero and C6-LCD. Verify the finished release before changing its `vX.Y.Z` pin.

Remote uses `remote-vX.Y.Z` and must be published with GitHub's `make_latest=false` so the repository's Latest remains Flight. Keep the Remote pin at `null` until hardware acceptance and recovery checks are complete.

For each enabled product, record the approved `tag` and the SHA-256 of its exact `SHA256SUMS.txt` file in `checksums_sha256`. Check this digest against the locally approved assets before merging. The builder verifies the release status, digests, partition map and matching USB and update images. Flight keeps `firmware/latest.json`. An enabled Remote gets `remote/firmware/latest.json` and a separate `remote/firmware/<version>/s3-216/` directory. A failed channel blocks deployment of both. Revert a pin to restore a catalog. Device rollback requires separate testing.

To reproduce the build from the repository root with GitHub CLI, Python 3 and Node 24, use an empty output directory.

```sh
npm ci --prefix tools/web-installer --ignore-scripts --no-audit --no-fund
python tests/test_release_selection.py
python tools/build_pages.py
ROTORREC_PAGES=build-pages node --test tests/test_online.mjs tests/test_web_configurator.mjs tests/test_bf_setup.mjs
python -m http.server 8000 --bind 127.0.0.1 --directory build-pages
```

For a fully local release check, add `--release flight.json --assets flight-directory --out build-pages-local` to the build command. When the Remote pin is set, also supply `--remote-release remote.json --remote-assets remote-directory`. Each JSON file must be the GitHub response for the selected tag.

The browser uses same-origin HTTPS and verifies each download against the published catalog. This checks integrity and assumes the repository and Pages deployment are trusted. No serial data is sent to the server. The installer uses the [Espressif browser loader](https://github.com/espressif/esptool-js) over native USB Serial/JTAG. A matching chip and capacity cannot identify the PCB. The user must confirm the exact board. Test both physical boards separately before claiming hardware acceptance.
