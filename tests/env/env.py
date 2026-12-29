#!/usr/bin/env python3
"""Environment checks: whether the PC and the adapter are ready for building and reception. They install and change nothing.

  build-tools  whether the PC is ready to build
  computer     whether the CPU, the video encoder and the graphics card keep up; no adapter needed
  adapter      driver or access, USB 3 port, losses at 40 MS/s; no transmitter needed
  picture      live picture: channel, latency, losses; needs a transmitter that is on

The files in windows/ and ubuntu/ run them. The VRX built in this project is checked, and if there is none, the installed
one. computer needs the development version: python tools/dev.py build windows|ubuntu. Exit code: 0 all good, 1 something to fix. The limits come from specification/prd.md (Q1, Q2, Q6).
"""
import os
import platform
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.request
from pathlib import Path
from urllib.parse import urlsplit

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import dev  # noqa: E402

WINDOWS, WSL = dev.HOST == "windows", dev.WSL
DELAY_MS, DELAY_WHOLE_MS, DELAY_99_MS, AGE_MS = 10, 15, 30, 30  # Q1, Q1 with whole fields (V12), Q2
LOSS = 0.001                                                    # as in core/session/usb_rules.h: below this the port counts as good

TARGETS = ("windows", "android") if WINDOWS else ("ubuntu", "windows", "android")  # WSL builds Ubuntu from Windows
problems = 0


def good(text):
    print("  good   ", text, flush=True)


def note(text):
    print("  note   ", text, flush=True)


def bad(text, fix=""):
    global problems
    problems += 1
    print("  BAD    ", text, flush=True)
    if fix:
        print("          ->", fix, flush=True)


def judge(fine, text, fix=""):
    good(text) if fine else bad(text, fix)


# --- VRX programs ---------------------------------------------------------------------------------

def folder():
    built = dev.staged(dev.HOST) / ("" if WINDOWS else "bin")
    installed = Path(os.environ["ProgramFiles"], "VRX") if WINDOWS else Path("/usr/lib/vrx/bin")
    for one in (built, installed):
        if (one / ("vrx-cli" + dev.EXE)).exists():
            return one
    dev.fail("VRX not found. Build it first: " + ("build-windows.cmd" if WINDOWS else "bash build-ubuntu.sh"))


def simulated(name):
    """A program from the development version: only it has the simulator."""
    tree = dev.tree(dev.HOST, simulator=True)
    path = tree / "bin" / (name + ".exe") if WINDOWS else tree / {"vrx": "app/vrx", "vrx-cli": "tools/cli/vrx-cli"}[name]
    if not path.exists():
        dev.fail(f"the development version is needed, only it has the simulator. Build it first: python tools/dev.py build {dev.HOST}")
    return path


def ask(name, *args, seconds):
    """The exit code and everything the program printed. Code None: did not answer in time."""
    sim = "sim" in args or "--sim" in args
    try:
        done = subprocess.run([str(simulated(name) if sim else folder() / (name + dev.EXE)), *map(str, args)], env=dev.environment(dev.HOST) if sim else None, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              stdin=subprocess.DEVNULL, timeout=seconds, encoding="utf-8", errors="replace")
        return done.returncode, done.stdout
    except subprocess.TimeoutExpired:
        return None, ""


def number(pattern, text):
    """The last number that matches, or None."""
    found = re.findall(pattern, text)
    return float(found[-1]) if found else None


def window(name, *args, wait, measure):
    """Opens the app and returns (median, 99 %, fields/s, loss fraction, log) or None."""
    if not WINDOWS and not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        return bad("no graphical session", "run the check from the desktop, not over ssh")
    with tempfile.TemporaryDirectory() as log:
        code, text = ask("vrx", *args, "--log", log, "--do", f"wait:{wait * 1000};measure:{name},{measure * 1000}", seconds=wait + measure + 25)
        journal = "".join(p.read_text(encoding="utf-8", errors="replace") for p in Path(log).glob("*.log"))
    found = re.search(r"latency ([\d.]+) ms, 99 % ([\d.]+) ms; draws \d+/s, fields (\d+)/s; .* lost (\d+) \+ (\d+) \+ (\d+) of (\d+)", text)
    if "error while loading shared libraries" in text:
        library = text.split("libraries: ")[1].split(":")[0]
        return bad(f"the app did not open: the system lacks {library}", f"install the built package, it adds the required libraries: sudo apt install ./build/ubuntu/{dev.PACKAGE}-ubuntu-x64.deb")
    if code != 0 or not found:
        return bad(f"the app did not open (code {code})", (text.strip().splitlines() or ["it reported nothing"])[-1])
    *lost, all_banks = map(int, found.groups()[3:])
    return float(found[1]), float(found[2]), int(found[3]), sum(lost) / max(all_banks, 1), journal


def judge_picture(seen):
    delay, delay_99, fields, loss, journal = seen
    card = re.search(r"graphics: (.+)", journal)
    if card:
        slow = re.search(r"llvmpipe|softpipe|Basic Render|WARP", card[1])
        note(f"the CPU draws ({card[1]}): install the graphics driver") if slow else good(f"graphics card: {card[1]}")
    whole = re.findall(r"whole fields (on|off)", journal)[-1:] == ["on"]
    limit = DELAY_WHOLE_MS if whole else DELAY_MS
    judge(delay <= limit and delay_99 <= DELAY_99_MS, f"latency {delay} ms, up to {delay_99} ms in 99 % of frames (limits {limit} and {DELAY_99_MS})",
          "close other programs that load the PC and check the graphics driver")
    return fields, loss


# --- checks ---------------------------------------------------------------------------------------

def build_tools():
    if WINDOWS:
        good(f"Windows {platform.version()}")
    else:
        system = platform.freedesktop_os_release()
        (good if system.get("VERSION_ID") == "24.04" and system.get("ID") == "ubuntu" else note)(f"{system.get('PRETTY_NAME')}, the build is tested on Ubuntu 24.04")
    judge(platform.machine().lower() in ("amd64", "x86_64"), f"processor {platform.machine()}", "the build is supported only on x64")
    good(f"Python {platform.python_version()}")

    site = "https://git-scm.com/downloads/win"
    if not shutil.which("git"):
        bad("no git", site if WINDOWS else "sudo apt install git")
    elif WINDOWS and not dev.git_bash().exists():
        bad("git without the bash shell, which builds the video encoders", "install Git for Windows: " + site)
    else:
        good("git")
    if not WINDOWS:
        missing = sorted({name for target in TARGETS for name in dev.missing_packages(target)})
        judge(not missing, "missing Ubuntu packages: " + ", ".join(missing) if missing else "Ubuntu packages", "sudo apt install " + " ".join(missing))

    tools = {name: items for target in TARGETS for name, items in dev.needed_tools(target).items()}
    ready = {name: dev.installed(name, items) for name, items in tools.items()}
    for place, needed in ((dev.TOOLS, 1 if all(ready.values()) else 10), (dev.WORK, 2)):
        near = next(p for p in (place, *place.parents) if p.exists())
        free = shutil.disk_usage(near).free / 1e9
        judge(free >= needed, f"{place}: {free:.0f} GB free, {needed} needed", "free up space" if WINDOWS else "free up space or set another folder: VRX_TOOLS, VRX_WORK")
    waiting = [name for name, there in ready.items() if not there]
    if waiting:
        note("the build will download: " + ", ".join(waiting))
        for host in sorted({urlsplit(item["url"]).netloc for name in waiting for item in tools[name]}):
            try:
                urllib.request.urlopen(urllib.request.Request(f"https://{host}/", method="HEAD", headers={"User-Agent": "curl/8"}), timeout=10)
                good(f"{host} answers")
            except urllib.error.HTTPError:  # the server is there, it just does not like empty requests
                good(f"{host} answers")
            except OSError as e:
                bad(f"{host} does not answer: {e}", "check the internet connection, proxy or antivirus")
    else:
        good("tools already downloaded: " + ", ".join(ready))
    if WINDOWS:
        ubuntu = dev.wsl_ubuntu()
        good(f"for the Ubuntu package: {ubuntu} in WSL") if ubuntu else note("the Ubuntu package needs Ubuntu in WSL: wsl --install -d Ubuntu-24.04")


def processor():
    if WINDOWS:
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
            return winreg.QueryValueEx(key, "ProcessorNameString")[0].strip()
    found = re.search(r"model name\s*: (.+)", Path("/proc/cpuinfo").read_text())
    return found[1] if found else platform.machine()


def computer():
    threads = os.cpu_count() or 1
    judge(threads >= 4, f"{processor()}, threads: {threads}", "at least 4 cores are needed")

    print("  ...      the heaviest reception: weak signal, two antennas, all settings, recording (10 s)", flush=True)
    with tempfile.TemporaryDirectory() as videos:
        code, text = ask("vrx-cli", "sim", "--seconds", 10, "--all", "--antenna", "ab", "--snr", 12, "--video", videos, seconds=45)
    rows = re.findall(r"^ *[\d.]+  \S+ +([\d.]+) +[\d.]+ +[\d.]+ \(([\d.]+)\) +(\d+)/(\d+)/(\d+)", text, re.M)[1:]  # the first second: preparation
    if code != 0 or not rows:
        return bad("the core could not keep up" if rows else "the core did not start", (text.strip().splitlines() or [f"code {code}"])[-1])
    lost, age = sum(map(int, rows[-1][2:])), max(float(row[1]) for row in rows)
    load = number(r"load: ([\d.]+)", text)
    judge(lost == 0 and age <= AGE_MS, f"processor: {load} cores, blocks lost: {lost}, oldest data {age} ms (limit {AGE_MS})",
          "close other programs; if that does not help, the processor is too weak for the 'Weak signal' mode")
    encoder, missed = re.search(r"Encoder: ([^,]+)", text), number(r"missing from the recording: (\d+)", text)
    if not encoder or encoder[1] == "none" or "video saved" not in text:
        bad("video recording does not work")
    elif missed and missed > 3:  # over 1 % of 10 seconds
        bad(f"recording ({encoder[1]}) cannot keep up, frames skipped: {missed:.0f}", "update the graphics driver")
    elif missed:
        note(f"video recording: encoder {encoder[1]}, frames skipped: {missed:.0f}")
    else:
        (note if encoder[1] == "software" else good)(f"video recording: encoder {encoder[1]}")

    print("  ...      the app window off screen, a picture from the simulator (11 s)", flush=True)
    seen = window("computer", "--aside", "--sim", wait=3, measure=8)
    if seen:
        fields, loss = judge_picture(seen)
        judge(fields >= 45 and loss == 0, f"picture: {fields} fields per second, losses {loss:.2%}")


def access():
    """Whether VRX can open the adapter."""
    code, text = ask("vrx-setup", "check", seconds=20)
    count = number(r"setup: (\d+) adapters", text)
    if count is None:
        bad(f"vrx-setup did not answer (code {code})", text.strip())
    elif count == 0:
        bad("RTL8812BU/8822B adapter is not connected", "WSL does not see USB: run tests\\env\\windows\\adapter.cmd on Windows" if WSL
            else "plug it into a USB 3 port: it is blue or marked SS")
    elif code:
        bad("the adapter is there, but VRX has no access to it: it works as Wi-Fi now", "install VRX from build or press the Install button in it" if WINDOWS
            else "install VRX from build or press the Allow button in it")
    else:
        good("the adapter is connected, access is there")
        return True
    return False


ADVICE = {"busy": "close VRX and other programs that work with it", "USB 2": "plug the adapter into a USB 3 port (blue or SS), without an extension cable",
          "does not start": "unplug the adapter for 10 seconds and plug it in again", "no permission": "unplug the adapter for 10 seconds and plug it in again"}


def radio(*args, seconds):
    """vrx-cli with the adapter. None if reception did not start."""
    code, text = ask("vrx-cli", *args, "--seconds", seconds, seconds=seconds + 20)
    if code in (0, 1):  # 1: no video, which does not matter for the adapter to work
        return text
    why = "the program did not answer in time" if code is None else (text.strip().splitlines() or [f"the program stopped, code {code}"])[-1]
    return bad(why, next((fix for word, fix in ADVICE.items() if word in why), ""))


def adapter():
    if not access():
        return
    print("  ...      USB port: 40 MS/s without a break (25 s)", flush=True)
    text = radio("adapter", "R8", "--check", seconds=25)
    if text is None:
        return
    port = re.search(r"USB port: (.+), lost ([\d.]+) %", text)
    if not port:
        return bad("the port check did not finish", "run it again; if it repeats, try another USB 3 port")
    better = "another USB 3 port: at the back of the PC, without a hub or extension cable"
    advice = "try " + better
    if port[1] == "small losses":
        note(f"USB port: {port[1]}, {port[2]} %. Better use {better}")
    else:
        judge(port[1] == "good", f"USB port: {port[1]}, lost {port[2]} %", advice)
    restarts = number(r"(\d+)$", text.split("\nAverage")[0].rstrip())
    judge(not restarts, f"stream restarts: {restarts or 0:.0f}", advice)


def picture():
    if not access():
        return
    print("  ...      looking for a transmitter (6 s)", flush=True)
    text = radio("scan", "adapter", seconds=6)
    if text is None:
        return
    heard = re.findall(r"VIDEO +([\d.]+) MHz ±[\d.]+ +([\d.]+) dB +(\S+)", text)
    if not heard:
        return bad("no transmitter heard", "turn it on and bring it closer: analog video, 5.8 GHz")
    mhz, level, channel = max(heard, key=lambda one: float(one[1]))
    good(f"transmitter: {channel}, {float(mhz):.0f} MHz, {level} dB over noise")
    print("  ...      live picture, the window will close by itself (20 s)", flush=True)
    seen = window("picture", wait=7, measure=13)
    if seen:
        fields, loss = judge_picture(seen)
        judge(fields >= 45, f"picture: {fields} fields per second", "bring the transmitter closer")
        judge(loss <= LOSS, f"losses: {loss:.2%} (limit {LOSS:.1%})", "run the adapter check: it shows whether the USB port copes")


def main():
    if WINDOWS:
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stderr.reconfigure(encoding="utf-8")
    checks = {"build-tools": ("PC for building", build_tools), "computer": ("PC speed", computer), "adapter": ("Adapter", adapter), "picture": ("Live picture", picture)}
    if len(sys.argv) != 2 or sys.argv[1] not in checks:
        sys.exit(__doc__)
    name, check = checks[sys.argv[1]]
    print(name + ("" if check is build_tools else f": VRX from {simulated('vrx').parent if check is computer else folder()}"))
    check()
    print("\nAll good" if not problems else f"\nTo fix: {problems}")
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
