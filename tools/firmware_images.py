"""On-disk identity and layout checks shared by CI, local builds and Pages."""
import hashlib
import io
import json
import struct
from typing import NamedTuple
from zipfile import ZipFile


def check(condition, message):
    if not condition:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Board(NamedTuple):
    name: str
    target: str
    chip: int
    flash: int
    slot: int

    @property
    def product(self):
        return "QuadREC-Remote" if self.target == "esp32s3" else "RotorREC"

    @property
    def ota(self):
        return 0x1e000 if self.target == "esp32s3" else 0xf000

    @property
    def files(self):
        return {"bootloader/bootloader.bin": 0, "partition_table/partition-table.bin": 0x8000,
                "ota_data_initial.bin": self.ota, self.name + ".bin": 0x20000}

    @property
    def settings(self):
        return {"flash_mode": "dio", "flash_freq": "80m", "flash_size": f"{self.flash}MB"}

    def partition_table(self):
        parts = [(1, 2, 0x9000, self.ota - 0x9000, b"nvs"), (1, 0, self.ota, 0x2000, b"otadata"),
                 (0, 16, 0x20000, self.slot, b"ota_0"), (0, 17, 0x20000 + self.slot, self.slot, b"ota_1")]
        header = b"".join(struct.pack("<HBBII16sI", 0x50aa, *p, 0) for p in parts)
        trailer = b"\xeb\xeb" + b"\xff" * 14 + hashlib.md5(header, usedforsecurity=False).digest()
        return (header + trailer).ljust(0xc00, b"\xff")


BOARDS = {
    "c3": Board("rotorrec_esp32c3", "esp32c3", 5, 4, 0x1f0000),
    "r1": Board("rotorrec_c3_mini_r1", "esp32c3", 5, 4, 0x1f0000),
    "r4": Board("rotorrec_c3_mini_r4", "esp32c3", 5, 4, 0x1f0000),
    "c6": Board("rotorrec_esp32c6", "esp32c6", 13, 8, 0x3f0000),
    "remote": Board("quadrec_remote_s3_216", "esp32s3", 9, 16, 0x7f0000),
}


def _check_image(board, image):
    check(len(image) >= 64 and len(image) % 4 == 0 and image[0] == 0xe9 and
          int.from_bytes(image[12:14], "little") == board.chip and image[23] == 1 and
          hashlib.sha256(image[:-32]).digest() == image[-32:], "Wrong chip or damaged ESP image")


def _application_identity(board, version, app):
    check(288 <= len(app) <= board.slot, "Image will not fit")
    _check_image(board, app)
    check(app[32:36] == b"\x32\x54\xcd\xab" and app[48:80].split(b"\0")[0] == version.encode() and
          app[80:112].split(b"\0")[0] == board.name.encode(), "Firmware descriptor mismatch")
    return dict(product=board.product, board=board.name, version=version, protocol=1, layout=1, size=len(app),
                sha256=sha(app), elf_sha256=app[176:208].hex())


def validate(board, version, images):
    check(set(images) == set(board.files) | {"flash_args"}, "Unexpected installer files")
    args = images["flash_args"].decode("ascii").split()
    flags = [item for key, value in board.settings.items() for item in ("--" + key, value)]
    check(len(args) == 14 and args[:6] == flags and
          {name: int(addr, 0) for addr, name in zip(args[6::2], args[7::2])} == board.files,
          "Unexpected USB flash arguments")
    check(0x20000 + 2 * board.slot == board.flash * 1024 * 1024, "Invalid slot geometry")
    check(images["partition_table/partition-table.bin"] == board.partition_table(), "Unexpected partition layout")
    check(images["ota_data_initial.bin"] == b"\xff" * 0x2000, "Unexpected initial OTA data")
    boot = images["bootloader/bootloader.bin"]
    check(len(boot) <= 0x8000, "Image will not fit")
    _check_image(board, boot)
    # esptool encodes 80 MHz as 0xf on C3/S3 and 0x0 on C6.
    check(boot[2:4] == bytes([2, {4: 0x2f, 8: 0x30, 16: 0x4f}[board.flash]]),
          "Unexpected flash size or mode")
    return _application_identity(board, version, images[board.name + ".bin"])


def read_build(board, folder):
    meta = json.loads((folder / "project_description.json").read_bytes())
    check(meta["app_elf"] == board.name + ".elf" and meta["app_bin"] == board.name + ".bin",
          "Unexpected build output names")
    images = {name: (folder / name).read_bytes() for name in (*board.files, "flash_args")}
    elf = (folder / meta["app_elf"]).read_bytes()
    check(elf.startswith(b"\x7fELF") and hashlib.sha256(elf).digest() == images[meta["app_bin"]][176:208],
          "Application differs from the linked ELF")
    return images


def entry(archive, name, limit):
    item, = [i for i in archive.infolist() if i.filename == name]
    check(0 < item.file_size <= limit, "Unexpected size: " + name)
    return archive.read(item)


def verify_packages(board, version, usb, update, build=None):
    with ZipFile(io.BytesIO(usb)) as archive:
        names = archive.namelist()
        check(len(names) == len(set(names)), "Duplicate USB entry")
        for name in names:
            if name in board.files or name in ("flash_args", "INSTALL.md", "README.md", "README.txt"):
                continue
            check(name.startswith("notices/") and ".." not in name.split("/") and
                  "\\" not in name and not name.lower().endswith((".bin", ".elf", ".zip")),
                  "Unexpected USB entry: " + name)
        images = {name: entry(archive, name, board.slot if name == board.name + ".bin" else 0x8000)
                  for name in (*board.files, "flash_args")}
    expected = verify_update(board, version, update, images)
    if build is not None:
        check(images == read_build(board, build), "USB package differs from the specified build")
    return images, expected


def verify_update(board, version, update, installer=None):
    """Check OTA-only packages too, without inventing a USB identity for a Mini."""
    with ZipFile(io.BytesIO(update)) as archive:
        check(sorted(archive.namelist()) == ["app.bin", "manifest.json"], "Unexpected update contents")
        app = entry(archive, "app.bin", board.slot)
        if installer is None:
            expected = _application_identity(board, version, app)
        else:
            expected = validate(board, version, installer)
            check(installer[board.name + ".bin"] == app, "Installer and update images differ")
        manifest = json.loads(entry(archive, "manifest.json", 4096))
        check(manifest == expected and all(type(manifest[k]) is type(v) for k, v in expected.items()),
              "Application identity mismatch")
    return expected
