#!/usr/bin/env python3
"""Would the picture tests notice a mistake? Changes the decoder in one place at a time and runs the tests on it.

  python tests/mutants.py           all changes, about a minute
  python tests/mutants.py specks    only those with this word in the name

Run it after changing core/analog or the tests. The project files stay as they are: a changed file is compiled in
.build/<system>-dev/mutants. BROKEN changes must fail a test. BETTER ones make the picture better or just as good and must
pass: the tests check quality, they do not record today's picture. When the text to change is no longer in the code, the
script stops: rewrite the change for the new code. Exit code: 0 all good, 1 not.
"""
import concurrent.futures
import json
import os
import re
import shlex
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import dev  # noqa: E402

TESTS = ("picture_test", "analog_test")  # the first one is faster and names the filter
PICTURE, COLOUR, DECODER, FRONT, SPECKS = "picture", "colour", "decoder", "front_end", "sparkles"

BROKEN = [
    ("noise filter: does nothing", PICTURE, "if (options_.noise_filter && options_.comb && noise > 0.7f) smooth", "if (false) smooth"),
    ("noise filter: blurs edges", PICTURE, "    return t * t;\n", "    return t * 0 + 1;\n"),
    ("noise filter: also on a clean picture", PICTURE, "noise > 0.7f) smooth(line, above, noise, colour_noise)", "true) smooth(line, above, 20, 20)"),
    ("noise filter: threshold 9 -> 5", PICTURE, "1 / (9 * noise * noise)", "1 / (5 * noise * noise)"),
    ("noise filter: without the line above", PICTURE, "const Yuv &up = above ? above->now : in;", "const Yuv &up = in; (void)above;"),
    ("smooth lines: no search for the direction", PICTURE, "const bool better = cost < best[at];", "const bool better = false;"),
    ("smooth lines: still areas lose sharpness", PICTURE, "const float have = middle.filled ? 1.f : 0.f;", "const float have = 0;"),
    ("smooth lines: combing on motion", PICTURE, "const float weave = have * std::clamp(1 - (moved - still) * range, 0.f, 1.f);", "const float weave = have + 0 * (moved + still + range);"),
    ("smooth lines: motion noticed four times later", PICTURE, "const float still = 3 + 2.5f * noise", "const float still = 12 + 10 * noise"),
    ("smooth lines: gray in-between lines", PICTURE, "convert(middle, out_.data());", "middle.y.fill(50), middle.u.fill(0), middle.v.fill(0), convert(middle, out_.data());"),
    ("auto levels: do nothing", PICTURE, "options_.auto_levels ? black_ : standard_->setup_ire, white = options_.auto_levels ? white_ : 100", "standard_->setup_ire, white = 100"),
    ("auto levels: white always at 75", PICTURE, "white_ += 0.05f * (white - white_);", "white_ += 0.05f * (75 - white_) + 0 * white;"),
    ("auto levels: white by the median", PICTURE, "level(0.995)", "level(0.4)"),
    ("auto levels: a dark scene becomes bright", PICTURE, "75.f, 115.f", "20.f, 115.f"),
    ("brightness: 5 levels up", PICTURE, "const float y = (line.y[k] - black) * gain;", "const float y = (line.y[k] - black) * gain + 5;"),
    ("comb: does nothing", COLOUR, "if (comb && (above || below)) {", "if (false) {"),
    ("comb: removes 90 %", COLOUR, "0.5f * (b[k] - neighbour)", "0.5f * (b[k] - 0.9f * neighbour)"),
    ("color: PAL lines not averaged", COLOUR, "const bool follows = last_number_ == line.number - 1;", "const bool follows = false;"),
    ("color: band 1.1 -> 0.4 MHz", COLOUR, "low_pass(kLowTaps, 1.1 /", "low_pass(kLowTaps, 0.4 /"),
    ("color: band 1.1 -> 0.9 MHz", COLOUR, "low_pass(kLowTaps, 1.1 /", "low_pass(kLowTaps, 0.9 /"),
    ("picture: 6 pixels to the right", COLOUR, "kPad + standard_->active;\n    if (!on_)", "kPad + standard_->active - 6;\n    if (!on_)"),
    ("picture: band 6 -> 2.5 MHz", DECODER, "low_pass(kFine + 1, 6 / kVideoMhz", "low_pass(kFine + 1, 2.5 / kVideoMhz"),
    ("hide glitches: does nothing", DECODER, "if (line.torn && (options_.hold_torn || line.missing)) return;", "if (line.torn && line.missing) return;"),
    ("channel filter: 9 -> 6 MHz", FRONT, "kHalfBandMhz = 9;", "kHalfBandMhz = 6;"),
    ("weak signal: does nothing", FRONT, "weak_ = mode.weak_signal && ", "weak_ = false && "),
    ("specks: not removed", SPECKS, "if (near_[k] >= limit) continue;", "if (true) continue;"),
    ("specks: filled with the average", SPECKS, "v += gap.video[g][s] * known[s];", "v += 0 * gap.video[g][s] * known[s];"),
    ("specks: only the deepest are found", SPECKS, "kNear = 0.2f", "kNear = 0.1f"),
    ("specks: the spurious turn stays", SPECKS, "kSlip = 0.6f", "kSlip = 60.f"),
    ("specks: letters taken for them", SPECKS, "kNear = 0.2f", "kNear = 0.9f"),
]
BETTER = [
    ("noise filter: threshold 9 -> 12", PICTURE, "1 / (9 * noise * noise)", "1 / (12 * noise * noise)"),
    ("noise filter: threshold 9 -> 16", PICTURE, "1 / (9 * noise * noise)", "1 / (16 * noise * noise)"),
    ("noise filter: threshold for color 9 -> 12", PICTURE, "1 / (9 * colour_noise * colour_noise + 1)", "1 / (12 * colour_noise * colour_noise + 1)"),
    ("smooth lines: motion noticed earlier", PICTURE, "const float still = 3 + 2.5f * noise", "const float still = 2.5f + 2.2f * noise"),
    ("auto levels: settle four times faster", PICTURE, "white_ += 0.05f", "white_ += 0.2f"),
    ("color: band 1.1 -> 1.3 MHz", COLOUR, "low_pass(kLowTaps, 1.1 /", "low_pass(kLowTaps, 1.3 /"),
    ("specks: found a little further", SPECKS, "kNear = 0.2f", "kNear = 0.25f"),
]


def source(name):
    return ROOT / "core" / "analog" / f"{name}.cpp"


class Bench:
    def __init__(self):
        self.env = dev.build(dev.HOST, *TESTS)
        self.tree = dev.tree(dev.HOST, simulator=True)
        self.folder = self.tree / "mutants"
        self.folder.mkdir(exist_ok=True)
        self.commands = {Path(e["file"]).resolve(): shlex.split(e["command"].replace("\\", "/")) for e in json.loads((self.tree / "compile_commands.json").read_text(encoding="utf-8"))
                         if "/core/analog/" in e["file"].replace("\\", "/")}

    def call(self, *cmd):
        done = subprocess.run([str(c) for c in cmd], cwd=self.tree, env=self.env, capture_output=True, encoding="utf-8", errors="replace")
        if done.returncode:
            dev.fail(done.stderr.strip() or done.stdout.strip())

    def run(self, test, changed=None):
        """What the test did not like, empty if it passed. The changed object goes first, so the same one from the library stays out."""
        program = self.folder / f"{changed.stem if changed else 'as-is'}-{test}{dev.EXE}"
        compiler = next(iter(self.commands.values()))[0]
        own, = (self.tree / "tests" / "unit" / "CMakeFiles" / f"{test}.dir").glob(f"{test}.cpp.o*")
        self.call(compiler, *(["-static"] if dev.EXE else []), own, *([changed] if changed else []), self.tree / "core" / "libvrx_parts.a", "-o", program, *([] if dev.EXE else ["-lpthread"]))
        try:
            done = subprocess.run([str(program)], env=self.env, capture_output=True, encoding="utf-8", errors="replace", timeout=120)
        except subprocess.TimeoutExpired:
            return ["no answer in 120 s"]
        finally:
            program.unlink(missing_ok=True)
        if done.returncode == 0:
            return []
        over = [f"{what.strip()} {got} > {most}" for what, got, most in re.findall(r"^  (.+?) +(-?[\d.]+), limit ([\d.]+)$", done.stdout, re.M) if float(got) > float(most)]
        return over or re.findall(r"^FAIL +(.+)$", done.stdout, re.M) or [f"stopped with code {done.returncode}"]

    def change(self, number, name, old, new):
        text = source(name).read_text(encoding="utf-8")
        copy, made = self.folder / f"{number}.cpp", self.folder / f"{number}.o"
        copy.write_text(text.replace(old, new), encoding="utf-8")
        cmd = list(self.commands[source(name)])
        cmd[cmd.index("-c") + 1], cmd[cmd.index("-o") + 1] = copy, made
        self.call(*cmd, "-w")
        return made


def main():
    if dev.HOST == "windows":
        sys.stdout.reconfigure(encoding="utf-8")
    word = sys.argv[1] if len(sys.argv) == 2 else ""
    if len(sys.argv) > 2 or word.startswith("-"):
        sys.exit(__doc__)
    changes = [(broken, *c) for broken, group in ((True, BROKEN), (False, BETTER)) for c in group if word in c[0]]
    if not changes:
        dev.fail(f"no change with '{word}' in the name")
    gone = [what for _, what, name, old, _ in changes if source(name).read_text(encoding="utf-8").count(old) != 1]
    if gone:
        dev.fail("the code has changed, rewrite these changes in tests/mutants.py: " + "; ".join(gone))
    bench = Bench()

    def judge(number):
        _, _, name, old, new = changes[number]
        made = bench.change(number, name, old, new)
        return next((found for found in (bench.run(test, made) for test in TESTS) if found), [])

    cores = os.cpu_count() or 1
    wrong = 0
    with concurrent.futures.ThreadPoolExecutor(min(5, max(1, cores // 3))) as pool:  # as many as dev.py test runs at once
        untouched = [found for test in TESTS for found in bench.run(test)]
        if untouched:
            dev.fail("the tests fail without any changes: " + "; ".join(untouched))
        for (broken, what, *_), found in zip(changes, pool.map(judge, range(len(changes)))):
            fine = bool(found) == broken
            wrong += not fine
            verdict = ("caught" if found else "NOT CAUGHT") if broken else ("REJECTED" if found else "passes")
            print(f"  {'broken' if broken else 'better'}  {what:46} {verdict:11} {'; '.join(found[:2])}", flush=True)
    print(f"\n{len(changes) - wrong} of {len(changes)} as they should be")
    sys.exit(1 if wrong else 0)


if __name__ == "__main__":
    main()
