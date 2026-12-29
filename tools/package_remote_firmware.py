"""Make and read back local S3 packages. No serial, network or release operations."""
import argparse
import io
import json
from pathlib import Path
import re
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

from firmware_images import BOARDS, check, read_build, sha, validate, verify_packages

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT / "apps/remote"
BOARD = BOARDS["remote"]


def archive(files):
    stream = io.BytesIO()
    with ZipFile(stream, "w") as z:
        for name, value in sorted(files.items()):
            z.writestr(ZipInfo(name), value, compress_type=ZIP_DEFLATED)
    return stream.getvalue()


def notices(meta):
    idf = Path(meta["idf_path"])
    compiler = Path(meta["c_compiler"]).parents[1] / "share/licenses"
    managed = PROJECT / "managed_components"
    sources = {name: ROOT / name for name in (
        "LICENSE", "THIRD_PARTY_NOTICES.md", "components/dji_camera_sdk/LICENSE",
        "docs/licenses/action2-mit.txt", "docs/licenses/display-fonts.txt", "docs/licenses/tlsf-bsd.txt",
        "apps/remote/fonts/README.md", "apps/remote/fonts/OFL.txt", "apps/remote/dependencies.lock")}
    for name, path in {
        "Apache-2.0": "LICENSE",
        "FreeRTOS-MIT": "components/freertos/FreeRTOS-Kernel/LICENSE.md",
        "TinyCrypt": "components/bt/common/tinycrypt/LICENSE",
        "ESP32-S3-controller": "components/bt/controller/lib_esp32c3_family/README.md",
        "ESP32-S3-controller-license": "components/bt/controller/lib_esp32c3_family/LICENSE",
        "Coexistence": "components/esp_coex/lib/LICENSE",
        "PHY": "components/esp_phy/lib/LICENSE",
        "Mbed-TLS": "components/mbedtls/mbedtls/LICENSE",
        "ESP-IDF-Newlib": "components/newlib/COPYING.NEWLIB",
    }.items():
        sources[f"esp-idf/{name}.txt"] = idf / path
    for name, path in {"Newlib": "newlib/COPYING.NEWLIB", "GPL-3.0": "gcc/COPYING3",
                       "GCC-runtime-exception": "gcc/COPYING.RUNTIME"}.items():
        sources[f"xtensa-esp-elf/{name}.txt"] = compiler / path
    sources["lvgl/LICENCE.txt"] = managed / "lvgl__lvgl/LICENCE.txt"
    sources["lvgl/COPYRIGHTS.md"] = managed / "lvgl__lvgl/COPYRIGHTS.md"
    for name in ("espressif__esp_lcd_co5300", "espressif__esp_lcd_touch",
                 "waveshare__esp_lcd_touch_cst9217", "espressif__cmake_utilities"):
        sources[name + "/license.txt"] = managed / name / "license.txt"
    result = {name: path.read_bytes() for name, path in sources.items()}
    for name, source in {"UBSan": "esp_system/ubsan.c", "XT-HAL": "xtensa/include/xtensa/hal.h",
                         "XT-core": "xtensa/esp32s3/include/xtensa/config/core.h"}.items():
        header = (idf / "components" / source).read_bytes()
        notice = header.split(b"#include", 1)[0] if name == "UBSan" else header.split(b"#ifndef", 1)[0]
        check(b"Copyright" in notice and len(notice) < 6000, f"Review {name} notice")
        result[f"esp-idf/{name}.txt"] = notice
    return result


def package(build, output):
    version = (PROJECT / "version.txt").read_text().strip()
    check(re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?", version), "Bad version")
    meta = json.loads((build / "project_description.json").read_bytes())
    args = json.loads((build / "flasher_args.json").read_bytes())
    config = (build / "sdkconfig").read_text(encoding="utf8").splitlines()
    check(meta["target"] == BOARD.target and meta["project_name"] == BOARD.name and
          meta["project_version"] == version and "CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y" in config and
          "CONFIG_SPIRAM_MODE_OCT=y" in config, "Wrong project, PSRAM, version or rollback settings")
    check(args["flash_settings"] == BOARD.settings and args["flash_files"] ==
          {hex(addr): name for name, addr in BOARD.files.items()}, "Wrong S3 flash map")
    images = read_build(BOARD, build)
    manifest = validate(BOARD, version, images)
    legal = notices(meta)
    prefix = f"QuadREC-Remote-{version}-"
    update = archive({"app.bin": images[BOARD.name + ".bin"],
                      "manifest.json": json.dumps(manifest, separators=(",", ":")).encode()})
    usb = archive(images | {"INSTALL.md": (PROJECT / "INSTALL.md").read_bytes()} |
                  {"notices/" + key: data for key, data in legal.items()})
    verify_packages(BOARD, version, usb, update, build)
    files = {prefix + "s3-216-usb.zip": usb, prefix + "s3-216-update.zip": update,
             prefix + "notices.zip": archive(legal)}
    files["SHA256SUMS.txt"] = "".join(f"{sha(data)}  {name}\n"
                                      for name, data in sorted(files.items())).encode()
    dest = output / version
    dest.mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        (dest / name).write_bytes(data)
        check((dest / name).read_bytes() == data, "Package readback failed for " + name)
    print(f"Verified {BOARD.name} {version}, {manifest['size']} bytes, output {dest}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=ROOT / "build-remote-s3")
    parser.add_argument("--out", type=Path, default=ROOT / "build-remote-packages")
    args = parser.parse_args()
    package(args.build, args.out)
