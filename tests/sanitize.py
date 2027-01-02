#!/usr/bin/env python3
"""Does the core read or write outside its memory, and do its threads share data without protection? The unit tests run with the
compiler's own checks, which see also what does not spoil the result today.

  python3 tests/sanitize.py            both checks, about 7 minutes
  python3 tests/sanitize.py memory     addresses, vector boundaries, undefined behavior
  python3 tests/sanitize.py threads    data races

Needs Ubuntu with g++; on Windows it starts itself in WSL. The build lives apart from the usual one. The tests run several times
slower here, so those that need the usual speed are left out.
"""
import os
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from itertools import chain
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import dev  # noqa: E402

CHECKS = {
    "memory": ("-fsanitize=address,undefined -fno-sanitize-recover=undefined -D_GLIBCXX_SANITIZE_VECTOR=1",
               ["analog_test", "scan_test", "decode_test", "picture_test", "signal_test", "pipeline_test", "feed_test", "queue_test", "rules_test", "journal_test",
                "log_test", "driver_log_test"]),
    "threads": ("-fsanitize=thread -Wno-tsan", ["decode_test", "pipeline_test", "feed_test", "queue_test", "log_test", "driver_log_test"]),
}
# It waits for the pipeline a limited time. Next to the heavy tests it does not get enough of the processor and fails without a
# reason, so it runs after them, alone
ALONE = {"pipeline_test"}


def check(name):
    flags, tests = CHECKS[name]
    tree = dev.WORK / f"ubuntu-{name}"
    env = dev.environment("ubuntu")
    cmake = dev.TOOLS / "cmake" / "bin" / "cmake"
    if not cmake.exists():
        dev.fail("first run: python3 tools/dev.py setup ubuntu")
    dev.run(cmake, "--preset", "ubuntu", "-B", tree, "-Wno-dev", "-DVRX_DEV=ON", "-DVRX_APP=OFF", "-DVRX_VERSION=0.0.0", f"-DVRX_COMMIT={name}",
            f"-DCMAKE_CXX_FLAGS={flags} -g1", f"-DCMAKE_EXE_LINKER_FLAGS={flags.split()[0]}", env=env)
    dev.run(cmake, "--build", tree, *(a for t in tests for a in ("--target", t)), env=env)

    def run(test):
        start = time.monotonic()
        program, = (p for p in tree.rglob(test) if p.is_file())
        # Addresses without randomness: with it the thread check does not start on newer kernels
        done = subprocess.run(["setarch", "-R", str(program)], env=env, capture_output=True, encoding="utf-8", errors="replace")
        return done, time.monotonic() - start

    wrong = 0
    together, alone = [t for t in tests if t not in ALONE], [t for t in tests if t in ALONE]
    with ThreadPoolExecutor(min(5, max(1, (os.cpu_count() or 1) // 3))) as pool:
        # The second part starts only when all of the first have finished
        for test, (done, seconds) in chain(zip(together, pool.map(run, together)), ((t, run(t)) for t in alone)):
            wrong += done.returncode != 0
            print(f"  {name:8} {test:16} {'ok' if done.returncode == 0 else 'WRONG':6} {seconds:4.0f} s", flush=True)
            if done.returncode:
                print("\n".join(done.stderr.strip().splitlines()[:40] + done.stdout.strip().splitlines()[-20:]), flush=True)
    return wrong


def main():
    names = sys.argv[1:] or list(CHECKS)
    if any(n not in CHECKS for n in names):
        sys.exit(__doc__)
    if dev.HOST == "windows":
        ubuntu = dev.wsl_ubuntu() or dev.fail("this check needs Ubuntu in WSL: wsl --install -d Ubuntu-24.04")
        sys.exit(subprocess.run(["wsl.exe", "-d", ubuntu, "--cd", str(ROOT), "-e", "python3", "tests/sanitize.py", *names]).returncode)
    sys.exit(1 if sum(check(n) for n in names) else 0)


if __name__ == "__main__":
    main()
