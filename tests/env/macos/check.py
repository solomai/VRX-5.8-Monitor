"""Checks on a Mac without a person and without an adapter, for .github/workflows/tests.yml. The app takes the screenshots itself
(app/cpp/steps.h), so no screen recording permission is needed.

  python3 check.py window APP FOLDER    the window of the development version with the simulator
  python3 check.py package DMG FOLDER   the ready package: installs, opens and needs nothing from the Mac it was built on
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

WINDOW = {  # screenshot: steps before it
    "video": "wait:6000",
    "settings": "wait:4000;set:panel=true;wait:800",
    "map": "wait:3000;key:C;wait:7000",  # by the key: it also checks the letters
    "no-indicators": "wait:4000;key:I;wait:1500",
}
PACKAGE = {
    "start": "wait:4000",
    "package-settings": "wait:2000;set:panel=true;wait:1500",  # loads the folder dialogs too
}
MACH_O = (b"\xcf\xfa\xed\xfe", b"\xca\xfe\xba\xbe")  # for one processor, for several
failed = []


def check(good, text):
    print(("ok      " if good else "FAILED  ") + text, flush=True)
    if not good:
        failed.append(text)
        print(f"::error::{text}".replace("\n", "%0A"), flush=True)  # an annotation of the GitHub run


def ask(*cmd, seconds=60):
    try:
        done = subprocess.run([str(c) for c in cmd], stdin=subprocess.DEVNULL, capture_output=True, text=True, errors="replace", timeout=seconds)
        return done.returncode, (done.stdout + done.stderr).strip()
    except subprocess.TimeoutExpired:
        return None, f"no answer in {seconds} s"


def screenshots(app, folder, shots, *options, after=""):
    for name, steps in shots.items():
        shot = Path(folder).resolve() / f"{name}.png"
        with tempfile.TemporaryDirectory() as log:
            code, text = ask(app / "Contents" / "MacOS" / "vrx", *options, "--log", log, "--do", f"{steps};shot:{shot}{after}")
            journal = "".join(p.read_text(encoding="utf-8", errors="replace") for p in Path(log).glob("*.log"))
        check(code == 0 and shot.exists(), f"window {name}: code {code}")
        qt = [line for line in journal.splitlines() if " qt: " in line]
        check(not qt, f"window {name}: {len(qt)} messages from Qt")
        print(text, journal, sep="\n")
        for line in re.findall(r"(?:graphics|encoder):.*", journal) + re.findall(r".*: latency.*", text):
            print(f"::notice title={name}::{line}")


def window(app, folder):
    screenshots(Path(app), folder, WINDOW, "--sim", after=";measure:picture,3000")


def package(image, folder):
    with tempfile.TemporaryDirectory() as place:
        disk, app = Path(place) / "disk", Path(place) / "Applications" / "VRX 5.8 Monitor.app"
        code, text = ask("hdiutil", "attach", "-nobrowse", "-readonly", "-mountpoint", disk, image)
        check(code == 0, f"the disk image opens: {text.splitlines()[-1]}")
        check({p.name for p in disk.iterdir() if p.name[0] != "."} == {app.name, "Applications"}, "only the app and the link to Applications are in it")
        check(ask("ditto", disk / app.name, app)[0] == 0, "the app is copied")
        ask("hdiutil", "detach", disk)
        code, text = ask("codesign", "--verify", "--deep", "--strict", "--verbose=2", app)
        check(code == 0, f"the signature is whole: {text}")
        files = [p for p in app.rglob("*") if p.is_file() and not p.is_symlink()]
        programs = [p for p in files if p.open("rb").read(4) in MACH_O]
        for one in programs:
            check(ask("lipo", "-archs", one)[1] == "arm64", f"{one.relative_to(app)}: for arm64 only")
            foreign = [line.split()[0] for line in ask("otool", "-L", one)[1].splitlines()[1:]
                       if not line.split()[0].startswith(("@rpath/", "@executable_path/", "@loader_path/", "/System/Library/", "/usr/lib/"))]
            check(not foreign, f"{one.relative_to(app)}: needs nothing outside the app {foreign or ''}")
        print(f"::notice title=package::{Path(image).stat().st_size / 1e6:.0f} MB, installed {sum(p.stat().st_size for p in files) / 1e6:.0f} MB, {len(programs)} programs and libraries")
        check((app / "Contents" / "Resources" / "licenses" / "README.txt").exists(), "the licenses are inside")
        code, text = ask(app / "Contents" / "MacOS" / "vrx-cli", "adapter", "R8", "--seconds", "2")
        check(code in (1, 2), f"vrx-cli without an adapter: code {code}, {text.splitlines()[-1:]}")
        screenshots(app, folder, PACKAGE)


if __name__ == "__main__":
    Path(sys.argv[3]).mkdir(parents=True, exist_ok=True)
    {"window": window, "package": package}[sys.argv[1]](sys.argv[2], sys.argv[3])
    sys.exit(1 if failed else 0)
