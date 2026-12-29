"""Opens the window of the development version with the simulator, takes screenshots and checks that they show what they should:
python3 window.py APP FOLDER. A screenshot is taken by the app itself, so the check needs no screen recording permission."""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

SHOTS = {  # name: steps, app/cpp/steps.h
    "video": "wait:6000;shot:{}",
    "settings": "wait:4000;set:panel=true;wait:800;shot:{}",
    "map": "wait:3000;key:C;wait:7000;shot:{}",      # by the key: it also checks the letters
    "indicators": "wait:4000;key:I;wait:1500;shot:{}",
}


def main(app, folder):
    program = Path(app) / "Contents" / "MacOS" / "vrx"
    Path(folder).mkdir(parents=True, exist_ok=True)
    good = True
    for name, steps in SHOTS.items():
        shot = Path(folder).resolve() / f"{name}.png"
        with tempfile.TemporaryDirectory() as log:
            try:
                done = subprocess.run([str(program), "--sim", "--log", log, "--do", steps.format(shot) + (";measure:picture,5000" if name == "video" else "")],
                                      capture_output=True, text=True, errors="replace", timeout=60)
                code, text = done.returncode, done.stdout + done.stderr
            except subprocess.TimeoutExpired as e:
                code, text = None, str(e)
            journal = "".join(p.read_text(encoding="utf-8", errors="replace") for p in Path(log).glob("*.log"))
        good &= code == 0 and shot.exists()
        print(f"{name}: code {code}, {shot.stat().st_size if shot.exists() else 0} bytes")
        print(text.strip())
        if name == "video" or code != 0:
            print(journal)
            for line in re.findall(r"(?:graphics|record|encoder).*", journal) + re.findall(r"picture: latency.*", text):
                print(f"::notice title=macOS window::{line}")
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main(*sys.argv[1:3]))
