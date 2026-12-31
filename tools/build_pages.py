"""Stage the public site from the independently reviewed, stable product tags."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from zipfile import ZipFile

from firmware_images import BOARDS, check, entry, sha, verify_packages, verify_update

ROOT = Path(__file__).resolve().parents[1]
WEB = ROOT / "tools/web-configurator"
INSTALL = ROOT / "tools/web-installer"
REPO = "flosean/QuadREC"
PINS = ROOT / "config/releases.json"
SEMVER = r"(?:0|[1-9][0-9]{0,5})(?:\.(?:0|[1-9][0-9]{0,5})){2}"


def check_pins(pins):
    check(isinstance(pins, dict) and set(pins) == {"flight", "remote"}, "Expected both release channels")
    for channel, prefix in (("flight", "v"), ("remote", "remote-v")):
        pin = pins[channel]
        if channel == "remote" and pin is None:
            continue
        check(isinstance(pin, dict) and set(pin) == {"tag", "checksums_sha256"} and
              isinstance(pin["checksums_sha256"], str) and re.fullmatch("[0-9a-f]{64}", pin["checksums_sha256"]),
              "Select an approved checksum file for " + channel)
        tag = pin["tag"]
        check(isinstance(tag, str) and re.fullmatch(prefix + SEMVER, tag), "Invalid stable tag for " + channel)


def package_prefix(version):
    name = "RotorREC" if tuple(map(int, version.split("."))) <= (1, 5, 0) else "QuadREC"
    return f"{name}-{version}-"


def stage_release(channel, pin, source, root):
    tag = pin["tag"]
    remote = channel == "remote"
    version = tag.removeprefix("remote-v" if remote else "v")
    prefix = f"QuadREC-Remote-{version}-" if remote else package_prefix(version)
    boards = {"s3-216": BOARDS["remote"]} if remote else {key: BOARDS[key] for key in ("c3", "c6")}
    fw = root / "remote/firmware" if remote else root / "firmware"
    raw = source[0].read_bytes() if source else subprocess.check_output(
        ["gh", "api", f"repos/{REPO}/releases/tags/{tag}"])
    release = json.loads(raw)
    check(release["tag_name"] == tag and release["draft"] is False and release["prerelease"] is False and
          release["html_url"] == f"https://github.com/{REPO}/releases/tag/{tag}",
          "Expected the approved stable tag " + tag)
    names = [prefix + chip + "-" + kind + ".zip" for chip in boards for kind in ("usb", "update")]
    version_tuple = tuple(map(int, version.split(".")))
    # Published checksums through 2.0.2 pin the original filename.
    mini = prefix + ("r5-update.zip" if version_tuple <= (2, 0, 2) else "mini-c3-update.zip")
    if not remote and version_tuple >= (1, 5, 6):
        names.append(mini)
    configurator = prefix + "configurator.zip"
    if not remote and (version_tuple >= (1, 5, 5) or
                       any(a["name"] == configurator for a in release["assets"])):
        names.append(configurator)
    names.extend([prefix + "notices.zip", "SHA256SUMS.txt"])
    with tempfile.TemporaryDirectory() as tmp:
        folder = source[1] if source else Path(tmp)
        if not source:
            subprocess.run(["gh", "release", "download", tag, "-R", REPO, "-D", str(folder)] +
                           [arg for name in names for arg in ("-p", name)], check=True)
        files = {}
        for name in names:
            asset, = [a for a in release["assets"] if a["name"] == name]
            data = (folder / name).read_bytes()
            check(asset["state"] == "uploaded" and 0 < len(data) == asset["size"] <= 16_777_216 and
                  asset["digest"] == "sha256:" + sha(data), "Release digest mismatch: " + name)
            files[name] = data
    check(sha(files["SHA256SUMS.txt"]) == pin["checksums_sha256"], "Unapproved release checksum file")
    lines = files["SHA256SUMS.txt"].decode("ascii").splitlines()
    for name in names[:-1]:
        matches = [line for line in lines if line[64:].strip().lstrip("*") == name]
        check(matches == [sha(files[name]) + "  " + name], "Release checksum mismatch: " + name)
    with ZipFile(io.BytesIO(files[prefix + "notices.zip"])) as notices:
        entry(notices, "LICENSE", 65536)
    if configurator in files:
        with ZipFile(io.BytesIO(files[configurator])) as config:
            entry(config, "index.html", 8_388_608)
    manifest = {"schema": 1, "version": version, "boards": {}}
    for chip, board in boards.items():
        dest = fw / version / chip
        dest.mkdir(parents=True)
        usb = files[prefix + chip + "-usb.zip"]
        update = files[prefix + chip + "-update.zip"]
        images, identity = verify_packages(board, version, usb, update)
        assets = {"bootloader.bin": images["bootloader/bootloader.bin"],
                  "partitions.bin": images["partition_table/partition-table.bin"],
                  "otadata.bin": images["ota_data_initial.bin"],
                  "app.bin": images[board.name + ".bin"], "update.zip": update}
        result = {"elf_sha256": identity["elf_sha256"]}
        if remote:
            assets["usb.zip"] = usb
            result.update(product=board.product, target=board.target, layout=1, protocol=1, flash_mb=board.flash)
        for name, data in assets.items():
            result[name] = {"size": len(data), "sha256": sha(data),
                            "md5": hashlib.md5(data, usedforsecurity=False).hexdigest()}
            if name != "app.bin":
                (dest / name).write_bytes(data)
        manifest["boards"][board.name] = result
    if mini in files:
        # Keep the installed OTA identity and the existing hosted download path.
        board = BOARDS["r4"]
        update = files[mini]
        identity = verify_update(board, version, update)
        dest = fw / version / "r5"
        dest.mkdir(parents=True)
        (dest / "update.zip").write_bytes(update)
        # Same C3 ROM, DIO settings and layout 1. Share only the three boot
        # images from the verified C3 USB package, never its application.
        c3 = BOARDS["c3"]
        check(board.chip == c3.chip and board.settings == c3.settings and
              board.partition_table() == c3.partition_table(), "Mini boot layout mismatch")
        with ZipFile(io.BytesIO(update)) as package:
            app = entry(package, "app.bin", board.slot)
        result = {
            "elf_sha256": identity["elf_sha256"],
            "app.bin": {"size": len(app), "sha256": sha(app),
                        "md5": hashlib.md5(app, usedforsecurity=False).hexdigest()},
            "update.zip": {"size": len(update), "sha256": sha(update)},
        }
        for name in ("bootloader.bin", "partitions.bin", "otadata.bin"):
            result[name] = manifest["boards"][c3.name][name]
            shutil.copyfile(fw / version / "c3" / name, dest / name)
        manifest["boards"][board.name] = result
    (fw / "latest.json").write_text(json.dumps(manifest), encoding="utf8")
    (fw / "notices.zip").write_bytes(files[prefix + "notices.zip"])


def assemble(out, pins, sources):
    check_pins(pins)
    channels = [channel for channel in ("flight", "remote") if pins[channel] is not None]
    offline = {name for name, value in sources.items() if value}
    check(not offline or offline == set(channels), "Supply offline assets for exactly the selected releases")
    check(not out.exists() or not any(out.iterdir()), "Choose an empty output directory")
    # Both channels must pass before writing any site files to the requested output.
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp)
        for channel in channels:
            stage_release(channel, pins[channel], sources.get(channel), stage)
        render_site(stage)
        shutil.copytree(stage, out, dirs_exist_ok=True)


def read(file):
    return file.read_text(encoding="utf-8")


def render_site(out):
    shutil.copyfile(ROOT / "LICENSE", out / "LICENSE")
    for src, names in [(WEB, "app.mjs bf-setup-app.mjs bf-setup.mjs aux-detection.mjs protocol.mjs serial.mjs http.mjs sha256.mjs setup.mjs"),
                       (INSTALL, "online.mjs release.mjs flash.mjs install.mjs site.css")]:
        dest = out / src.name
        dest.mkdir()
        for name in names.split():
            shutil.copyfile(src / name, dest / name)
    vendor = INSTALL / "node_modules"
    shutil.copyfile(vendor / "esptool-js/bundle.js", out / "web-installer/esptool.js")
    notices = ["Espressif esptool-js 0.7.1, Copyright (c) 2023 Espressif Systems (Shanghai) Co. Ltd."]
    for dep in ["esptool-js/LICENSE", "atob-lite/LICENSE.md", "pako/LICENSE"]:
        notices.extend([dep, read(vendor / dep)])
    (out / "web-installer/licenses.txt").write_text("\n\n".join(notices), encoding="utf8")
    shutil.copyfile(WEB / "style.css", out / "style.css")

    def save(name, html):
        html = html.replace("</head>", '<link rel="stylesheet" href="web-installer/site.css">\n</head>')
        (out / name).write_text(html, encoding="utf8")

    index = read(WEB / "index.html")
    for marker, replacement in [
        ('src="app.mjs"', 'src="web-installer/online.mjs"'),
        ('href="README.md"', 'href="guide.html"'),
        ('First installation or reconnecting?', 'Wiring and reconnection help'),
        ('<details id="first-use">', read(INSTALL / "link.html") + '<details id="first-use">'),
        ('<div class="status-row">', '<a id="available" href="#firmware-section" hidden></a><div class="status-row">'),
        ('<label class="file-picker">', read(INSTALL / "firmware.html") +
         '<details id="local-package"><summary>Choose a local ZIP</summary><label class="file-picker">'),
        ('<button id="flash" class="primary" disabled>Start update</button>',
         '<button id="flash" class="primary" disabled>Install local update</button></div></details><div class="actions">'),
    ]:
        check(index.count(marker) == 1, "Configurator markup changed: " + marker)
        index = index.replace(marker, replacement)
    save("index.html", index)
    bf = read(WEB / "bf-setup.html").replace('src="bf-setup-app.mjs"', 'src="web-configurator/bf-setup-app.mjs"')
    save("bf-setup.html", bf)
    header = bf.split('<main id="main"')[0]
    for page, title, script in [("guide", "User guide", ""),
                                ("install", "Install firmware", '<script type="module" src="web-installer/install.mjs"></script>')]:
        head = header.replace('Betaflight AUX and OSD setup', title).replace(
            '<script type="module" src="web-configurator/bf-setup-app.mjs"></script>', script)
        if page == "install":
            head = head.replace('<body class="betaflight">', '<body class="betaflight" id="install-page">')
        save(page + ".html", head + read(INSTALL / (page + ".html")))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--release", type=Path, help="Local Flight release metadata")
    parser.add_argument("--assets", type=Path, help="Local Flight assets")
    parser.add_argument("--remote-release", type=Path, help="Local Remote release metadata")
    parser.add_argument("--remote-assets", type=Path, help="Local Remote assets")
    parser.add_argument("--out", type=Path, default=ROOT / "build-pages")
    options = parser.parse_args()
    sources = {}
    for name, meta, folder in (("flight", options.release, options.assets),
                               ("remote", options.remote_release, options.remote_assets)):
        check(bool(meta) == bool(folder), f"Supply both local {name} sources or neither")
        if meta:
            sources[name] = (meta, folder)
    pins = json.loads(PINS.read_bytes())
    assemble(options.out, pins, sources)
    print("Verified and staged " + ", ".join(pin["tag"] for pin in pins.values() if pin))


if __name__ == "__main__":
    main()
