"""Offline release routing. The short images are synthetic fixtures, never flashable."""
import hashlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build_pages as pages
from firmware_images import BOARDS, sha, validate, verify_packages


def archive(items):
    buf = io.BytesIO()
    with ZipFile(buf, "w") as z:
        for name, content in items.items():
            z.writestr(name, content)
    return buf.getvalue()


def image(board, version, boot=False):
    data = bytearray(256)
    data[0], data[12], data[23] = 0xe9, board.chip, 1
    data[2:4] = bytes([2, {4: 0x2f, 8: 0x30, 16: 0x4f}[board.flash]])
    if not boot:
        data[32:36] = b"\x32\x54\xcd\xab"
        data[48:48+len(version)] = version.encode()
        data[80:80+len(board.name)] = board.name.encode()
        data[176:208] = hashlib.sha256(b"\x7fELF" + board.name.encode()).digest()
    return bytes(data) + hashlib.sha256(data).digest()


def fixture(board, version):
    args = " ".join(f"--{key} {value}" for key, value in board.settings.items())
    args += "".join(f"\n{addr:#x} {name}" for name, addr in board.files.items())
    return {"flash_args": args.encode(), board.name + ".bin": image(board, version),
            "bootloader/bootloader.bin": image(board, version, True),
            "partition_table/partition-table.bin": board.partition_table(),
            "ota_data_initial.bin": b"\xff" * 8192}


def release(root, tag, r5_board=None, mini_key="r5"):
    folder = root / tag
    folder.mkdir()
    remote = tag.startswith("remote-")
    version = tag.split("v")[-1]
    prefix = f"QuadREC-Remote-{version}-" if remote else pages.package_prefix(version)
    files = {prefix + "notices.zip": archive({"LICENSE": b"test"})}
    if not remote:
        files[prefix + "configurator.zip"] = archive({"index.html": b"test", "bf-setup.html": b"test"})
    for key in (["remote"] if remote else ["c3", "c6"]):
        b = BOARDS[key]
        data = fixture(b, version)
        name = prefix + ("s3-216" if remote else key)
        files[name + "-usb.zip"] = archive(data)
        files[name + "-update.zip"] = archive({"manifest.json": json.dumps(validate(b, version, data)),
                                               "app.bin": data[b.name + ".bin"]})
    if r5_board:
        b = BOARDS[r5_board]
        data = fixture(b, version)
        files[prefix + mini_key + "-update.zip"] = archive({
            "manifest.json": json.dumps(validate(b, version, data)), "app.bin": data[b.name + ".bin"]})
    files["SHA256SUMS.txt"] = "".join(f"{sha(data)}  {name}\n" for name, data in files.items()).encode()
    info = {"tag_name": tag, "html_url": f"https://github.com/{pages.REPO}/releases/tag/{tag}",
            "draft": False, "prerelease": False, "assets": []}
    for name, data in files.items():
        (folder / name).write_bytes(data)
        info["assets"].append({"name": name, "state": "uploaded", "size": len(data),
                               "digest": "sha256:" + sha(data)})
    metadata = folder / "release.json"
    metadata.write_text(json.dumps(info))
    return metadata, folder


def pin(source):
    return {"tag": source[1].name, "checksums_sha256": sha((source[1] / "SHA256SUMS.txt").read_bytes())}


class Releases(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.flight = release(self.root, "v1.5.5")
        self.remote = release(self.root, "remote-v0.1.0")

    def build(self, name, flight=None, remote=None):
        flight = flight or self.flight
        out = self.root / name
        pins = {"flight": pin(flight), "remote": pin(remote) if remote else None}
        sources = {"flight": flight, "remote": remote}
        with patch.object(pages, "render_site"):
            pages.assemble(out, pins, sources)
        return {p.relative_to(out).as_posix(): p.read_bytes() for p in out.rglob("*") if p.is_file()}

    def test_independent_publication_and_rollback(self):
        original = self.build("flight")
        both = self.build("both", remote=self.remote)
        self.assertEqual(original, {k: v for k, v in both.items() if k.startswith("firmware/")})
        other = {k: v for k, v in both.items() if k.startswith("remote/")}
        self.assertIn("remote/firmware/latest.json", other)
        self.assertEqual(set(json.loads(original["firmware/latest.json"])["boards"]),
                         {"rotorrec_esp32c3", "rotorrec_esp32c6"})
        self.assertEqual(set(json.loads(other["remote/firmware/latest.json"])["boards"]),
                         {"quadrec_remote_s3_216"})
        new = self.build("new", remote=release(self.root, "remote-v0.2.0"))
        self.assertEqual(original, {k: v for k, v in new.items() if k.startswith("firmware/")})
        self.assertNotEqual(new["remote/firmware/latest.json"], other["remote/firmware/latest.json"])
        old = self.build("old", release(self.root, "v1.5.0"), self.remote)
        self.assertEqual(other, {k: v for k, v in old.items() if k.startswith("remote/")})
        self.assertEqual(both, self.build("restore", remote=self.remote))
        self.assertEqual(original, self.build("withdraw"))

    def test_mini_r5_update_and_expert_install_and_rollback(self):
        flight = release(self.root, "v1.5.6", r5_board="r4")
        current = self.build("current", flight)
        both = self.build("combined", flight, self.remote)
        self.assertEqual(current, {k: v for k, v in both.items() if k.startswith("firmware/")})
        boards = json.loads(current["firmware/latest.json"])["boards"]
        self.assertEqual(set(boards), {"rotorrec_esp32c3", "rotorrec_esp32c6", "rotorrec_c3_mini_r4"})
        r5 = boards["rotorrec_c3_mini_r4"]
        update = (flight[1] / "QuadREC-1.5.6-r5-update.zip").read_bytes()
        c3 = boards["rotorrec_esp32c3"]
        self.assertEqual(set(r5), set(c3))
        self.assertNotEqual(r5["app.bin"]["sha256"], c3["app.bin"]["sha256"])
        self.assertEqual(r5["update.zip"], {"size": len(update), "sha256": sha(update)})
        expected = {"firmware/1.5.6/r5/update.zip": update}
        for name in ("bootloader.bin", "partitions.bin", "otadata.bin"):
            self.assertEqual(r5[name], c3[name])
            expected["firmware/1.5.6/r5/" + name] = both["firmware/1.5.6/c3/" + name]
        self.assertEqual({k: v for k, v in both.items() if "/r5/" in k}, expected)
        older = self.build("rollback", self.flight, self.remote)
        self.assertFalse(any("/r5/" in k for k in older))
        self.assertEqual({k: v for k, v in both.items() if k.startswith("remote/")},
                         {k: v for k, v in older.items() if k.startswith("remote/")})

    def test_mini_c3_filename_keeps_installed_identity_and_download_route(self):
        for version, key in (("2.0.2", "r5"), ("2.0.3", "mini-c3")):
            flight = release(self.root, "v" + version, r5_board="r4", mini_key=key)
            staged = self.build("stage-" + version, flight)
            manifest = json.loads(staged["firmware/latest.json"])
            mini = manifest["boards"]["rotorrec_c3_mini_r4"]
            package = (flight[1] / f"QuadREC-{version}-{key}-update.zip").read_bytes()
            self.assertEqual(staged[f"firmware/{version}/r5/update.zip"], package)
            self.assertEqual(mini["update.zip"]["sha256"], sha(package))

    def test_new_mini_packages_require_new_filename_and_original_identity(self):
        for tag, board, key in (("v2.0.3", "r4", "r5"), ("v2.0.4", "c3", "mini-c3"),
                                ("v2.0.5", "r1", "mini-c3")):
            flight = release(self.root, tag, r5_board=board, mini_key=key)
            with self.subTest(tag=tag), self.assertRaises(ValueError):
                self.build("rejected", flight)
            self.assertFalse((self.root / "rejected").exists())

    def test_missing_or_wrong_mini_package_blocks_deployment(self):
        for tag, wrong in (("v1.5.6", None), ("v1.5.7", "c3"), ("v1.5.8", "remote")):
            flight = release(self.root, tag, r5_board=wrong)
            with self.subTest(board=wrong), self.assertRaises(ValueError):
                self.build("rejected", flight, self.remote)
            self.assertFalse((self.root / "rejected").exists())

    def test_pins_and_channels(self):
        self.assertEqual(pages.package_prefix("1.5.0"), "RotorREC-1.5.0-")
        for f, r in [("v1.5.5-rc1", None), ("remote-v1.0.0", None), ("v1.5.5", "v0.1.0"),
                     ("v1.5.5", "remote-v0.1.0-dev"), ("../tag", None), (None, None)]:
            with self.subTest(f=f, r=r), self.assertRaises(ValueError):
                pages.check_pins({"flight": pin(self.flight) | {"tag": f},
                                  "remote": (pin(self.remote) | {"tag": r}) if r else None})
        with self.assertRaises(ValueError):
            pages.assemble(self.root / "out", {"flight": pin(self.flight), "remote": None},
                           {"flight": self.flight, "remote": self.remote})
        with self.assertRaisesRegex(ValueError, "Unapproved"):
            pages.assemble(self.root / "out", {"flight": pin(self.flight) | {"checksums_sha256": "0" * 64},
                                               "remote": None}, {"flight": self.flight})

    def test_bad_metadata_never_stages(self):
        meta, folder = self.remote
        info = json.loads(meta.read_bytes())
        for changes in ({"prerelease": True}, {"draft": True}, {"tag_name": "remote-v0.1.1"},
                        {"assets": info["assets"][1:]}, {"html_url": "https://example.org/"}):
            meta.write_text(json.dumps(info | changes))
            with self.subTest(field=next(iter(changes))), self.assertRaises(ValueError):
                self.build("bad", remote=self.remote)
            self.assertFalse((self.root / "bad/firmware/latest.json").exists())
        meta.write_text(json.dumps(info))
        usb = next(folder.glob("*-usb.zip"))
        usb.write_bytes(usb.read_bytes() + b"?")
        with self.assertRaisesRegex(ValueError, "digest"):
            self.build("bad-digest", remote=self.remote)

    def test_configurator_and_sums(self):
        meta, folder = self.flight
        sums = folder / "SHA256SUMS.txt"
        data = sums.read_bytes()
        sums.write_bytes(b"x" + data[1:])
        info = json.loads(meta.read_bytes())
        next(a for a in info["assets"] if a["name"] == sums.name)["digest"] = "sha256:" + sha(sums.read_bytes())
        meta.write_text(json.dumps(info))
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.build("bad-checksum")
        sums.write_bytes(data + b"0"*64 + data[64:].splitlines(keepends=True)[0])
        asset = next(a for a in info["assets"] if a["name"] == sums.name)
        asset.update(size=sums.stat().st_size, digest="sha256:" + sha(sums.read_bytes()))
        meta.write_text(json.dumps(info))
        with self.assertRaisesRegex(ValueError, "checksum"):
            self.build("duplicate-checksum")
        next(folder.glob("*configurator.zip")).write_bytes(b"x")
        with self.assertRaisesRegex(ValueError, "digest"):
            self.build("bad-configurator")

    def test_invalid_layout_and_cross_product(self):
        v = "0.1.0"
        board = BOARDS["remote"]
        data = fixture(board, v)
        app = data[board.name + ".bin"]
        update = archive({"manifest.json": json.dumps(validate(board, v, data)), "app.bin": app})
        folder = self.root / "build"
        for name, payload in data.items():
            (folder / name).parent.mkdir(exist_ok=True, parents=True)
            (folder / name).write_bytes(payload)
        elf = folder / (board.name + ".elf")
        (folder / "project_description.json").write_text(json.dumps(
            {"app_elf": elf.name, "app_bin": board.name + ".bin"}))
        elf.write_bytes(b"\x7fELF" + board.name.encode())
        verify_packages(board, v, archive(data), update, folder)
        with self.assertRaisesRegex(ValueError, "Unexpected USB"):
            verify_packages(board, v, archive(data | {"rotorrec_esp32c3.bin": app}), update)
        elf.write_bytes(b"\x7fELFother")
        with self.assertRaisesRegex(ValueError, "linked ELF"):
            verify_packages(board, v, archive(data), update, folder)
        elf.write_bytes(b"\x7fELF" + board.name.encode())
        (folder / "bootloader/bootloader.bin").write_bytes(b"wrong")
        with self.assertRaisesRegex(ValueError, "differs"):
            verify_packages(board, v, archive(data), update, folder)
        for name in data:
            bad = data | {name: data[name][:-1] + b"\x00"}
            if bad[name] == data[name]:
                bad[name] = data[name][:-1] + b"\xff"
            with self.subTest(file=name), self.assertRaises(ValueError):
                verify_packages(board, v, archive(bad), update)
        for key in ("c3", "c6", "r1", "r4"):
            with self.subTest(board=key), self.assertRaises(ValueError):
                validate(BOARDS[key], v, data)
        wrong = archive({"manifest.json": json.dumps(validate(board, v, data)), "app.bin": image(BOARDS["c3"], v)})
        with self.assertRaisesRegex(ValueError, "differ"):
            verify_packages(board, v, archive(data), wrong)


if __name__ == "__main__":
    unittest.main()
