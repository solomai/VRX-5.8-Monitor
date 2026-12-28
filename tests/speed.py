#!/usr/bin/env python3
"""Is the core faster or slower than before? Compares the files of the project as they are now with another version.

  python tests/speed.py             with main
  python tests/speed.py <commit>    with any commit, branch or tag

Prints how much of one core each stage takes, about a minute. The two versions run in turn and the fastest round counts, but
other programs still get in the way: close them, and do not trust a difference of a few percent. That is why this is not a
test and does not run on GitHub.
"""
import json
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import dev  # noqa: E402

RUNS = 6
PARTS = ["analog/carrier", "analog/colour", "analog/coupling", "analog/decoder", "analog/front_end", "analog/picture", "analog/sparkles", "analog/sync", "record/look",
         "scan/spectrum", "source/sim_signal"]


def main():
    if dev.HOST == "windows":
        sys.stdout.reconfigure(encoding="utf-8")
    if len(sys.argv) > 2 or sys.argv[-1].startswith("-"):
        sys.exit(__doc__)
    before = sys.argv[1] if len(sys.argv) == 2 else "main"
    commit = subprocess.run(["git", "rev-parse", "--short", "--verify", before + "^{commit}"], cwd=ROOT, capture_output=True, text=True).stdout.strip()
    if not commit:
        dev.fail(f"there is no version '{before}'")
    env = dev.build(dev.HOST, "vrx_parts")
    tree = dev.tree(dev.HOST, simulator=True)
    folder = tree / "speed"
    shutil.rmtree(folder, ignore_errors=True)
    (folder / "old").mkdir(parents=True)
    files = subprocess.run(["git", "archive", commit, "core"], cwd=ROOT, capture_output=True, check=True).stdout
    subprocess.run(["tar", "-x"], cwd=folder / "old", input=files, check=True)
    commands = {e["file"].replace("\\", "/"): shlex.split(e["command"].replace("\\", "/")) for e in json.loads((tree / "compile_commands.json").read_text(encoding="utf-8"))}
    library = re.search(r"\S*libvrx_zlib\.a", (tree / "build.ninja").read_text(encoding="utf-8"))[0]
    here = (ROOT / "core").as_posix()

    def call(*cmd):
        done = subprocess.run([str(c) for c in cmd], cwd=tree, env=env, capture_output=True, encoding="utf-8", errors="replace")
        if done.returncode:
            dev.fail(done.stderr.strip() or done.stdout.strip())

    def program(name, core):
        """All the parts with the flags of the real build."""
        objects = []
        for part in [*PARTS, "speed"]:
            if part != "speed" and not Path(f"{core}/{part}.cpp").exists():  # an older version may not have it yet
                continue
            own = f"{here}/{part}.cpp"
            cmd = list(commands[own if part != "speed" else f"{here}/analog/decoder.cpp"])
            at = cmd.index("-c")
            cmd[at + 1] = ROOT / "tests" / "speed.cpp" if part == "speed" else f"{core}/{part}.cpp"
            objects.append(folder / f"{name}-{part.replace('/', '-')}.o")
            cmd[cmd.index("-o") + 1] = objects[-1]
            call(*(str(c).replace(here, core) if str(c).startswith("-I") else c for c in cmd), "-w")
        made = folder / (name + dev.EXE)
        call(cmd[0], *(["-static"] if dev.EXE else []), *objects, library, "-lpthread", "-o", made)
        return made

    versions = [program("old", (folder / "old" / "core").as_posix()), program("new", here)]
    print(f"\nPart of one core, 1.00 is a whole core. Before: {before} ({commit}), now: the files as they are\n", flush=True)
    seen = [{}, {}]
    for turn in range(RUNS):
        for k in (0, 1) if turn % 2 == 0 else (1, 0):
            for line in subprocess.run([str(versions[k])], env=env, capture_output=True, text=True, check=True).stdout.splitlines():
                stage, value = line.split("\t")
                seen[k].setdefault(stage, []).append(float(value))
    print(f"  {'':32}{'before':>8}{'now':>8}{'change':>9}{'spread':>9}")
    for stage, old in seen[0].items():
        new = seen[1][stage]
        spread = max(sorted(v)[len(v) // 2] / min(v) - 1 for v in (old, new))  # half of the runs are within this
        print(f"  {stage:32}{min(old):8.3f}{min(new):8.3f}{min(new) / min(old) - 1:+9.0%}{spread:9.0%}")


if __name__ == "__main__":
    main()
