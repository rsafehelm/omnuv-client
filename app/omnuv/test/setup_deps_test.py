"""Run with checks.sh deps. Replay v15 downloads to both unmodified scripts."""

import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import urllib.request
import zipfile


ROOT = Path(__file__).resolve().parents[3]
RELEASE = "https://github.com/moonlight-stream/moonlight-qt-deps/releases/download/v15/"
MAC = "macOS-universal.zip"
STEAM = "steamlink.zip"
X64 = "Windows-x64.zip"
ARM = "Windows-ARM64.zip"


def archive(name):
    path = Path("/v15") / name
    if not path.exists():
        with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
            download = Path(tmp) / name
            urllib.request.urlretrieve(RELEASE + name, download)
            download.replace(path)
    return path


def digest(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


class SetupDeps(unittest.TestCase):
    def exercise(self, system, target, members, changed=None):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        work = Path(tmp.name)
        for name in members:
            source = archive(name)
            copy = work / name.lower()
            if name == changed:
                # Still a good ZIP. Even the changed copy can be extracted.
                shutil.copyfile(source, copy)
                with zipfile.ZipFile(copy, "a") as z:
                    z.writestr("unexpected.txt", "changed")
            else:
                copy.symlink_to(source)

        if system == "Windows":
            shutil.copyfile(ROOT / "setup-deps.ps1", work / "setup-deps.ps1")
            curl = work / "curl.exe"
            curl.write_text("""#!/bin/sh
set -eu
while [ "$1" != -o ]; do shift; done
cp "$(basename "$3" | tr A-Z a-z)" "$2"
""")
            curl.chmod(0o755)
            command = ["pwsh", "-NoProfile", "-File", "setup-deps.ps1"]
        else:
            command = [sys.executable, "-c", """
import platform, runpy, shutil, sys, urllib.request
platform.system = lambda: sys.argv[1]
urllib.request.urlretrieve = lambda url, dest: shutil.copyfile(url.split("/")[-1].lower(), dest)
runpy.run_path(sys.argv[2], run_name="__main__")
""", system, ROOT / "setup-deps.py"]

        scratch = work / "tmp"
        scratch.mkdir()
        output = work / "libs" / target
        output.mkdir(parents=True)
        installed = output / "installed.txt"
        installed.write_text("already installed")
        env = dict(os.environ, TEMP=str(scratch), TMPDIR=str(scratch),
                   PATH=f"{work}:{os.environ['PATH']}")
        run = subprocess.run(command, cwd=work, env=env, text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if changed:
            self.assertNotEqual(run.returncode, 0, run.stdout)
            self.assertNotIn("Extracting", run.stdout)
            self.assertEqual(list(output.iterdir()), [installed], run.stdout)
            self.assertFalse(any(scratch.rglob("*.zip")), run.stdout)
            # Only check the diagnostic here. The scripts supply their own pins.
            original = digest(archive(changed))
            altered = digest(work / changed.lower())
            self.assertIn(f"SHA-256 mismatch for {changed}: expected {original}, got {altered}",
                          run.stdout)
        else:
            self.assertEqual(run.returncode, 0, run.stdout)
            self.assertFalse(installed.exists())
            for name, member in members.items():
                with zipfile.ZipFile(archive(name)) as z:
                    self.assertEqual((output / member).read_bytes(), z.read(member))

    def check_archives(self, system, target, members):
        self.exercise(system, target, members)
        for name in members:
            with self.subTest(changed=name):
                self.exercise(system, target, members, name)

    def test_mac(self):
        self.check_archives("Darwin", "mac", {MAC: "include/opus.h"})

    def test_steamlink(self):
        self.check_archives("Linux", "steamlink", {STEAM: "include/opus.h"})

    def test_windows(self):
        self.check_archives("Windows", "windows", {
            X64: "include/x64/libavcodec/ac3_parser.h",
            ARM: "include/ARM64/libavcodec/ac3_parser.h",
        })


if __name__ == "__main__":
    unittest.main(verbosity=2)
