"""Check built ESP-IDF products on disk without probing or flashing a board."""
from pathlib import Path
import argparse
import json
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from firmware_images import BOARDS, check, read_build, sha, validate, verify_packages


def inspect(key, folder, packages=None):
    board = BOARDS[key]
    remote = key == "remote"
    project = ROOT / "apps/remote" if remote else ROOT
    version = (project / "version.txt").read_text().strip()
    meta = json.loads((folder / "project_description.json").read_bytes())
    args = json.loads((folder / "flasher_args.json").read_bytes())
    config = (folder / "sdkconfig").read_text(encoding="utf-8").splitlines()
    check(meta["target"] == board.target and meta["project_name"] == board.name and
          meta["project_version"] == version, "Wrong build or stale version")
    check("CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y" in config, "Rollback disabled")
    check(args["flash_settings"] == board.settings, "Flash settings mismatch")
    check(args["flash_files"] == {hex(addr): name for name, addr in board.files.items()},
          "USB installation map changed")
    components = set(meta["build_components"])
    check({"quadrec_camera", "dji_camera_sdk"} <= components, "Missing shared camera component")
    check(("lvgl__lvgl" in components) == (remote or key == "c6"), "LVGL dependency mismatch")
    check(("waveshare_c6_lcd" in components) == (key == "c6"), "Flight display leaked")
    for component in ("waveshare__esp_lcd_touch_cst9217", "espressif__esp_lcd_co5300"):
        check((component in components) == remote, "Remote display dependency mismatch")
    images = read_build(board, folder)
    manifest = validate(board, version, images)
    if packages:
        verify_packages(board, version, *(p.read_bytes() for p in packages), build=folder)
    return dict(product=board.name, version=version, size=manifest["size"], free=board.slot - manifest["size"],
                sha256=manifest["sha256"], partitions=sha(images["partition_table/partition-table.bin"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in BOARDS:
        parser.add_argument("--" + key, type=Path, metavar="BUILD_DIR")
    parser.add_argument("--packages", type=Path, nargs=2, metavar=("USB_ZIP", "UPDATE_ZIP"),
                        help="Compare an installer and update pair against one build")
    args = parser.parse_args()
    inputs = {key: path for key, path in vars(args).items() if path and key in BOARDS}
    if not inputs or (args.packages and len(inputs) != 1):
        parser.error("supply at least one build directory, or exactly one with --packages")
    print(json.dumps({key: inspect(key, folder, args.packages) for key, folder in inputs.items()}, indent=2))
