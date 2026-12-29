"""Check built ESP-IDF products on disk without probing or flashing a board."""
from pathlib import Path
import argparse
import hashlib
import json
import struct

ROOT = Path(__file__).resolve().parents[1]
# Expected identity, chip name, numeric chip id, flash MiB and application slot bytes.
BOARDS = {
    "c3": ("rotorrec_esp32c3", "esp32c3", 5, 4, 0x1F0000),
    "r1": ("rotorrec_c3_mini_r1", "esp32c3", 5, 4, 0x1F0000),
    "r4": ("rotorrec_c3_mini_r4", "esp32c3", 5, 4, 0x1F0000),
    "c6": ("rotorrec_esp32c6", "esp32c6", 13, 8, 0x3F0000),
    "remote": ("quadrec_remote_s3_216", "esp32s3", 9, 16, 0x7F0000),
}


def check(value, description):
    if not value:
        raise ValueError(description)


def inspect(board, folder):
    name, target, chip, flash, slot = BOARDS[board]
    remote = board == "remote"
    project = ROOT / "apps/remote" if remote else ROOT
    version = (project / "version.txt").read_text().strip()
    meta = json.loads((folder / "project_description.json").read_bytes())
    args = json.loads((folder / "flasher_args.json").read_bytes())
    config = (folder / "sdkconfig").read_text(encoding="utf-8").splitlines()
    check(meta["target"] == target and meta["project_name"] == name and
          meta["project_version"] == version, "Wrong build or stale version")
    check("CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y" in config, "Rollback disabled")
    check(args["flash_settings"]["flash_size"] == f"{flash}MB", "Flash size mismatch")
    ota = 0x1E000 if remote else 0xF000
    check(args["flash_files"] == {"0x0": "bootloader/bootloader.bin",
          "0x8000": "partition_table/partition-table.bin", hex(ota): "ota_data_initial.bin",
          "0x20000": name + ".bin"}, "USB installation map changed")
    parts = (folder / args["flash_files"]["0x8000"]).read_bytes()
    expected = [(1, 2, 0x9000, ota - 0x9000, b"nvs"), (1, 0, ota, 0x2000, b"otadata"),
                (0, 16, 0x20000, slot, b"ota_0"), (0, 17, 0x20000 + slot, slot, b"ota_1")]
    for i, wanted in enumerate(expected):
        magic, kind, subtype, start, size, label, flags = struct.unpack_from("<HBBII16sI", parts, 32 * i)
        check(magic == 0x50AA and not flags and (kind, subtype, start, size, label.rstrip(b"\0")) == wanted,
              f"Bad partition {i}")
    check(parts[128:130] == b"\xeb\xeb" and
          hashlib.md5(parts[:128], usedforsecurity=False).digest() == parts[144:160], "Partition checksum")
    check(0x20000 + 2 * slot == flash * 1024 * 1024, "Invalid slot geometry")
    check((folder / "ota_data_initial.bin").read_bytes() == b"\xff" * 0x2000, "Unexpected OTA state")
    components = set(meta["build_components"])
    check(("lvgl__lvgl" in components) == (remote or board == "c6"), "LVGL dependency mismatch")
    check(("waveshare_c6_lcd" in components) == (board == "c6"), "Flight display leaked")
    check(("waveshare__esp_lcd_touch_cst9217" in components) == remote, "Touch driver mismatch")
    app = (folder / (name + ".bin")).read_bytes()
    for blob in (app, (folder / "bootloader/bootloader.bin").read_bytes()):
        check(blob[0] == 0xE9 and int.from_bytes(blob[12:14], "little") == chip and
              blob[23] == 1 and hashlib.sha256(blob[:-32]).digest() == blob[-32:], "Wrong chip or damaged image")
    check(app[48:80].split(b"\0")[0] == version.encode() and app[80:112].split(b"\0")[0] == name.encode(),
          "Firmware descriptor mismatch")
    check(len(app) <= slot, "Image will not fit")
    return dict(product=name, version=version, size=len(app), free=slot - len(app),
                sha256=hashlib.sha256(app).hexdigest(), partitions=hashlib.sha256(parts).hexdigest())


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in BOARDS:
        parser.add_argument("--" + key, type=Path, metavar="BUILD_DIR")
    inputs = {key: path for key, path in vars(parser.parse_args()).items() if path}
    if not inputs:
        parser.error("supply at least one build directory")
    print(json.dumps({key: inspect(key, folder) for key, folder in inputs.items()}, indent=2))
