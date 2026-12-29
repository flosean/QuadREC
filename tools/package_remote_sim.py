"""Package the native Windows simulator, without IDF images or camera credentials."""
import hashlib
from pathlib import Path
import re
import subprocess
import tempfile
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

ROOT = Path(__file__).resolve().parents[1]
PROJECT = ROOT / "apps/remote"
BUILD = ROOT / "build-remote-sim"


def package():
    version = (PROJECT / "version.txt").read_text().strip()
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?", version):
        raise ValueError("Bad version")
    name = "QuadREC-Remote-" + version
    binary = "QuadREC-Remote.exe"
    lvgl = PROJECT / "managed_components/lvgl__lvgl"
    sources = {
        binary: BUILD / binary,
        "README-zh-TW.txt": PROJECT / "simulator/README-zh-TW.txt",
        "licenses/QuadREC.txt": ROOT / "LICENSE",
        "licenses/LVGL.txt": lvgl / "LICENCE.txt",
        "licenses/LVGL-copyrights.md": lvgl / "COPYRIGHTS.md",
        "licenses/fonts.md": PROJECT / "fonts/README.md",
        "licenses/display-fonts.txt": ROOT / "docs/licenses/display-fonts.txt",
        "licenses/OFL.txt": PROJECT / "fonts/OFL.txt",
    }
    files = {path: src.read_bytes() for path, src in sources.items()}
    files["SHA256SUMS.txt"] = "".join(
        f"{hashlib.sha256(data).hexdigest()}  {path}\n" for path, data in sorted(files.items())
    ).encode()
    output = ROOT / "output"
    output.mkdir(exist_ok=True)
    bundle = output / (name + "-win64.zip")
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        stage = Path(tmp)
        archive = stage / bundle.name
        with ZipFile(archive, "w") as z:
            for path, data in sorted(files.items()):
                z.writestr(ZipInfo(name + "/" + path), data, compress_type=ZIP_DEFLATED)
        # Verify the exact executable from the archive in a new, empty directory.
        with ZipFile(archive) as z:
            if set(z.namelist()) != {name + "/" + path for path in files}:
                raise ValueError("Unexpected simulator package contents")
            for path, data in files.items():
                if z.read(name + "/" + path) != data:
                    raise ValueError("Archive mismatch: " + path)
            z.extractall(stage)
        subprocess.run([str(stage / name / binary), "--check"], cwd=stage, check=True, timeout=30)
        for path, data in files.items():
            dest = output / name / path
            dest.parent.mkdir(exist_ok=True, parents=True)
            if not dest.exists() or dest.read_bytes() != data:
                (stage / name / path).replace(dest)
        archive.replace(bundle)
    print(f"Verified {bundle.name} ({bundle.stat().st_size} bytes)")
    print("SHA-256", hashlib.sha256(bundle.read_bytes()).hexdigest())


if __name__ == "__main__":
    package()
