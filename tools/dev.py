#!/usr/bin/env python3
"""Developer environment and build. Needs only Python 3.10+ and git.

  python tools/dev.py package windows|ubuntu|macos|android   everything from scratch to a ready package: build-*.cmd and build-*.sh do this.
                                                             Any package builds both on Windows and on Ubuntu, only macOS needs a Mac
  python tools/dev.py setup   windows|ubuntu|macos|android   only download the tools and the third-party code
  python tools/dev.py build   windows|ubuntu|macos|android   build the development version: with the simulator and tests
  python tools/dev.py test    windows|ubuntu|macos     build and run the unit tests; for Windows only on Windows
  python tools/dev.py driver  windows                  remake the driver package (only when
                                                       core/source/adapters.txt has changed; needs the Windows SDK)

android-emulator instead of android builds an APK for the emulator (x86_64), also with the simulator.
The Ubuntu package is built from Windows in WSL: the script launches itself there.

  build/<system>/    exactly one file: the ready package, enough for installation
  .build/<system>/   intermediate build files (another folder: the VRX_WORK variable), <system>-dev: the development version
  .tools/            tools (another folder: the VRX_TOOLS variable); versions and checksums in tools/pins.json
  third_party/       third-party code

The script does not change the system. In WSL the project may lie on a Windows drive: then the intermediate files and
the tools live in ~/.cache/vrx, since such a drive has no Linux file permissions, and .tools may already hold Windows tools.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request
import zipfile
from pathlib import Path

import notices

ROOT = Path(__file__).resolve().parent.parent
PINS = json.loads((ROOT / "tools" / "pins.json").read_text(encoding="utf-8"))
HOST = "windows" if os.name == "nt" else "macos" if sys.platform == "darwin" else "ubuntu"
WSL = HOST == "ubuntu" and "microsoft" in platform.release().lower()
ON_WINDOWS_DISK = WSL and ROOT.parts[1] == "mnt"
CACHE = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache") / "vrx"
TOOLS = Path(os.environ.get("VRX_TOOLS") or (CACHE / "tools" if ON_WINDOWS_DISK else ROOT / ".tools")).resolve()
WORK = Path(os.environ.get("VRX_WORK") or (CACHE / "-".join(ROOT.parts[1:]) if ON_WINDOWS_DISK else ROOT / ".build")).resolve()
EXE = ".exe" if HOST == "windows" else ""
PACKAGE = "vrx-5.8-monitor"  # the start of the ready package name
TEST_KEY = ROOT / ".tools" / "test.keystore"  # always in the project: the same on Windows and in WSL


def fail(text):
    sys.exit(f"Error: {text}")


def run(*cmd, env=None, cwd=ROOT):
    print("+", *cmd, flush=True)
    code = subprocess.run([str(c) for c in cmd], env=env, cwd=cwd).returncode
    if code:
        fail(f"the command exited with code {code}")


# --- downloading ----------------------------------------------------------------------------------

def download(item):
    """An archive in .tools/cache; a ready and intact file is not downloaded twice."""
    url, (algorithm, digest) = item["url"], item["hash"].split(":")
    path = TOOLS / "cache" / url.rsplit("/", 1)[1]
    path.parent.mkdir(parents=True, exist_ok=True)

    def good(p):
        with open(p, "rb") as f:
            return hashlib.file_digest(f, algorithm).hexdigest() == digest if hasattr(hashlib, "file_digest") \
                else hashlib.new(algorithm, f.read()).hexdigest() == digest

    if path.exists() and good(path):
        return path
    part, error = path.with_name(path.name + ".part"), None
    for attempt in range(8):
        try:
            request = urllib.request.Request(url, headers={"User-Agent": "curl/8"})
            with urllib.request.urlopen(request, timeout=60) as r, open(part, "wb") as f:
                shutil.copyfileobj(r, f, 1 << 20)
            if good(part):
                part.replace(path)
                print("downloaded", path.name, flush=True)
                return path
            error = "checksum does not match"
        except OSError as e:
            error = e
        time.sleep(2 * attempt + 1)
    fail(f"{url}: {error}")


def unpack(archive, into):
    into.mkdir(parents=True, exist_ok=True)
    cmake = TOOLS / "cmake" / "bin" / ("cmake" + EXE)
    if cmake.exists():  # handles both .7z and file permissions in .zip
        subprocess.run([str(cmake), "-E", "tar", "xf", str(archive)], cwd=into, check=True)
    elif archive.suffix == ".zip":
        zipfile.ZipFile(archive).extractall(into)
    else:
        with tarfile.open(archive) as t:
            t.extractall(into, filter="tar")


def move(source, target):
    """Windows antivirus holds freshly unpacked files for a while, so we keep trying for up to two minutes."""
    for _ in range(120):
        try:
            return source.replace(target)
        except PermissionError:
            time.sleep(1)
    fail(f"could not rename {source}")


def installed_mark(name):
    return TOOLS / "installed" / (name.replace("/", "_") + ".json")


def installed(name, items):
    mark = installed_mark(name)
    return (TOOLS / name).exists() and mark.exists() and mark.read_text() == json.dumps(items)


def install(name, items):
    """Unpacks next to it and renames, so an interrupted installation does not look finished."""
    if installed(name, items):
        return
    target, mark = TOOLS / name, installed_mark(name)
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        archives = list(pool.map(download, items))
    fresh = target.with_name(target.name + ".new")
    for old in (fresh, target):
        shutil.rmtree(old, ignore_errors=True)
    for item, archive in zip(items, archives):
        unpack(archive, fresh / item.get("into", ""))
    if any(i.get("strip") for i in items):
        inner = fresh
        for _ in range(max(i.get("strip", 0) for i in items)):
            inner = next(p for p in inner.iterdir() if p.is_dir())
        move(inner, target)
        shutil.rmtree(fresh)
    else:
        move(fresh, target)
    mark.parent.mkdir(exist_ok=True)
    mark.write_text(json.dumps(items))
    print("ready", target, flush=True)


def fetch_source(name, pin):
    """Exactly one commit without history. Local changes in third_party are not touched: we stop."""
    path = ROOT / "third_party" / name
    git = lambda *a: subprocess.run(["git", "-c", "core.autocrlf=false", "-C", str(path), *a],
                                    capture_output=True, text=True)
    if (path / ".git").exists() and git("rev-parse", "HEAD").stdout.startswith(pin["commit"]):
        if all(any((path / s).iterdir()) for s in pin.get("submodules", ())):
            return
    if path.exists() and git("status", "--porcelain").stdout.strip():
        fail(f"{path} has local changes")
    path.mkdir(parents=True, exist_ok=True)
    if not (path / ".git").exists():
        run("git", "init", "-q", path)
        run("git", "-C", path, "config", "core.autocrlf", "false")
        run("git", "-C", path, "remote", "add", "origin", pin["git"])
    run("git", "-C", path, "fetch", "-q", "--depth", "1", "origin", pin["commit"])
    run("git", "-C", path, "checkout", "-q", "--detach", "FETCH_HEAD")
    for s in pin.get("submodules", ()):
        run("git", "-c", "core.autocrlf=false", "-C", path, "submodule", "update", "-q", "--init", "--depth", "1", s)


def missing_packages(target):
    """What Ubuntu lacks. We ask the compiler itself about headers: they may lie outside /usr/include too."""
    programs = ["g++", "make"] + ([] if target.startswith("android") else ["nasm"])
    headers = {"ubuntu": {"GL/gl.h": "libgl-dev", "xkbcommon/xkbcommon.h": "libxkbcommon-dev"},
               "windows": {"zlib.h": "zlib1g-dev"}}.get(target, {})  # makensis needs zlib
    missing = [name for name in programs if not shutil.which(name)]
    for header, name in headers.items():
        if "g++" in missing or subprocess.run(["g++", "-E", "-x", "c++", "-include", header, "/dev/null"], capture_output=True).returncode:
            missing.append(name)
    return missing


def needed_tools(target):
    """Sets in pins.json: on: where we build, for: what we build. Qt programs (moc, qsb) are always needed, so qt: is Qt
    for this PC, while Qt for a system this PC is not lies separately."""
    groups = [f"on {HOST}"]
    for one in ("android", target) if target == "android-emulator" else (target,):
        groups += [f"on {HOST} for {one}", f"for {one}"]
    needed = {name: items for g in groups for name, items in PINS["tools"].get(g, {}).items()}
    needed["qt"] = PINS["qt"][HOST]
    if target in PINS["qt"]:
        needed[qt_folder(target)] = PINS["qt"][target]
    return needed


def qt_folder(target):
    return "qt" if target == HOST else {"android": "qt-android-arm64", "android-emulator": "qt-android-x64"}.get(target, f"qt-{target}")


def setup(target):
    if HOST == "macos" and subprocess.run(["xcode-select", "-p"], capture_output=True).returncode:
        fail("Apple's compiler is needed. Install it and run again:\n  xcode-select --install")
    if not shutil.which("git"):
        fail("git is needed: " + ("https://git-scm.com/downloads/win" if HOST == "windows" else "sudo apt install git"))
    missing = missing_packages(target) if HOST == "ubuntu" else []
    if missing:
        fail("packages are missing. Install them and run again:\n  sudo apt install " + " ".join(missing))
    for name, pin in PINS["sources"].items():
        fetch_source(name, pin)
    for name, items in needed_tools(target).items():
        install(name, items)
    codecs(target)
    if target == "windows":
        makensis()


def git_bash():
    """A POSIX shell for Windows: configure does not work without it, and it already comes with git."""
    home = Path(subprocess.run(["git", "--exec-path"], capture_output=True, text=True, check=True).stdout.strip()).parents[2]
    return home / "bin" / "bash.exe"


def codecs_folder(target):
    return "codecs-" + {"android": "arm64-v8a", "android-emulator": "x86_64"}.get(target, target)


def codecs(target):
    """Encoders for recording: a few minutes and only once, until the versions or the script itself change. Android has its
    own, from FFmpeg it needs only MP4 writing."""
    here, script, argument, name = ROOT / "third_party" / "codecs", "build.sh", target, codecs_folder(target)
    if target.startswith("android"):
        script, argument = "android.sh", name.removeprefix("codecs-")
        stamp = json.dumps([PINS["sources"]["ffmpeg"], needed_tools(target)["ndk"], (here / script).read_text(encoding="utf-8")])
    else:
        stamp = json.dumps([PINS["sources"], [p.read_text(encoding="utf-8") for p in sorted(here.iterdir()) if p.name != "android.sh"]])
    out, mark = TOOLS / name, TOOLS / "installed" / f"{name}.json"
    if out.exists() and mark.exists() and mark.read_text(encoding="utf-8") == stamp:
        return
    env, bash = environment(target), "bash"
    if HOST == "windows":
        bash = git_bash()
        if not bash.exists():
            fail(f"no {bash}: Git for Windows is needed")
        env["PATH"] = os.pathsep.join([str(TOOLS / "nasm"), env["PATH"]])
    print("Building the encoders for recording", flush=True)
    run(bash, (here / script).as_posix(), argument, out.as_posix(), env=env)
    mark.parent.mkdir(exist_ok=True)
    mark.write_text(stamp, encoding="utf-8")


def makensis():
    """Builds the Windows installer. Ubuntu's NSIS is older than ours, so makensis itself is built from the code of the same
    release, and everything that goes into the installer is taken from the ready NSIS, as on Windows."""
    if HOST == "windows":
        return TOOLS / "nsis" / "makensis.exe"
    path, source = TOOLS / "nsis" / "makensis", TOOLS / "nsis-source"
    if not path.exists():
        major, minor = re.search(r"nsis-(\d+)\.(\d+)-src", needed_tools("windows")["nsis-source"][0]["url"]).groups()
        options = {"VER_MAJOR": major, "VER_MINOR": minor, "PREFIX": source / "out", "NSIS_CONFIG_CONST_DATA_PATH": "no",
                   **{f"SKIP{part}": "all" for part in ("STUBS", "PLUGINS", "UTILS", "MISC", "DOC")}}
        run(sys.executable, TOOLS / "scons" / "scons.py", "-s", "-j", len(os.sched_getaffinity(0)),
            *(f"{k}={v}" for k, v in options.items()), "install-compiler", cwd=source)
        shutil.copy2(source / "out" / "makensis", path.with_suffix(".new"))
        path.with_suffix(".new").replace(path)
    return path


# --- building -------------------------------------------------------------------------------------

def environment(target):
    env = dict(os.environ, VRX_TOOLS=str(TOOLS))
    path = [TOOLS / "cmake" / "bin", TOOLS / "ninja"]
    if HOST == "windows":  # Qt tools need the C++ libraries from the compiler
        path += [TOOLS / "llvm-mingw" / "bin", TOOLS / "llvm-mingw" / "x86_64-w64-mingw32" / "bin", TOOLS / "qt" / "bin"]
    elif target == "windows":
        path += [TOOLS / "llvm-mingw" / "bin"]
    env["PATH"] = os.pathsep.join([*map(str, path), env.get("PATH", "")])
    if target.startswith("android"):  # Gradle and keys stay in .tools, not in the user's profile
        env.update(JAVA_HOME=str(TOOLS / "jdk"), GRADLE_USER_HOME=str(TOOLS / "gradle"),
                   ANDROID_HOME=str(TOOLS / "android-sdk"), ANDROID_SDK_ROOT=str(TOOLS / "android-sdk"),  # GitHub already has someone else's SDK
                   ANDROID_USER_HOME=str(TOOLS / "android-user"),
                   ANDROID_NDK_ROOT=str(TOOLS / "ndk"),  # build.gradle: what to strip symbols with
                   GRADLE_OPTS="-Dorg.gradle.daemon=false")  # no background process after the build
    return env


def tree(target, simulator=False):
    """The build folder. The simulator and tests live separately, so they do not get into the package."""
    return WORK / (target + ("-dev" if simulator else ""))


def build(target, *cmake_targets, simulator=True):
    env, out = environment(target), tree(target, simulator)
    if not (TOOLS / "cmake" / "bin").exists():
        fail(f"first run: python tools/dev.py setup {target}")
    cmake = TOOLS / "cmake" / "bin" / ("cmake" + EXE)
    run(cmake, "--preset", target, "-B", out, "-Wno-dev", f"-DVRX_DEV={'ON' if simulator else 'OFF'}",
        f"-DVRX_VERSION={version()}", f"-DVRX_COMMIT={commit()}", f"-DVRX_RELEASE={'ON' if release() else 'OFF'}", env=env)
    run(cmake, "--build", out, *(a for t in cmake_targets for a in ("--target", t)), env=env)
    return env


def test(target):
    env = build(target)
    # Tests check timing behavior too: with too few cores, concurrent ones disturb each other. On 4 cores (GitHub) one at a time
    cores = len(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else os.cpu_count()
    run(TOOLS / "cmake" / "bin" / ("ctest" + EXE), "--test-dir", tree(target, True) / "tests" / "unit",
        "-j", min(5, max(1, cores // 3)), "--output-on-failure", env=env)


def package(target):
    setup(target)
    if target.startswith("android"):
        simulator = target == "android-emulator"  # no adapter can be connected to the emulator, this APK is for development only
        licenses(target, tree(target, simulator))  # before the build: they are inside the APK
        env = build(target, "apk", simulator=simulator)
        built = tree(target, simulator) / "app" / "android-build"
        apks = sorted(built.glob("**/outputs/apk/release/*.apk"), key=lambda p: p.stat().st_mtime)
        if not apks:
            fail(f"APK not found in {built}")
        made = tree(target, simulator) / f"{PACKAGE}-android-{'x64' if simulator else 'arm64'}.apk"
        sign(apks[-1], made, env)
        return deliver(target, made)
    if target == "windows":
        check_driver()
    env = build(target, simulator=False)
    folder = staged(target)
    shutil.rmtree(folder, ignore_errors=True)
    run(TOOLS / "cmake" / "bin" / ("cmake" + EXE), "--install", WORK / target, "--prefix", folder, "--strip", env=env)
    if target == "macos":
        return deliver(target, disk_image(folder))
    licenses(target, folder)
    deliver(target, windows_installer(folder) if target == "windows" else debian_package(folder))
    if target == "ubuntu" and platform.freedesktop_os_release().get("VERSION_ID") != "24.04":
        print(f"Note: built on {platform.freedesktop_os_release().get('PRETTY_NAME')}. On an older Ubuntu the package may not "
              "install: for it to work on 24.04, build on 24.04")


def licenses(target, folder):
    notices.make(folder / "licenses", target, version(), TOOLS / qt_folder(target), TOOLS / codecs_folder(target))


def staged(target):
    """What goes into the package, laid out as files. The tests/env check programs are taken from here too."""
    return WORK / target / f"vrx-{target}-{'arm64' if target == 'macos' else 'x64'}"


def deliver(target, made):
    """A package gets into build/<system>/ only whole, and nothing else is there."""
    folder = ROOT / "build" / target
    try:
        if folder.exists():
            shutil.rmtree(folder)
        folder.mkdir(parents=True)
        shutil.copyfile(made, folder / made.name)
    except OSError as e:
        fail(f"could not update {folder}: {e.strerror}. Close the program that holds this folder and run again")
    made.unlink()
    print(f"\nDone: {folder / made.name} ({(folder / made.name).stat().st_size / 1e6:.0f} MB)")


def git(*args):
    """What git answers about the project. Empty if it refuses or this is not a repository."""
    if not (ROOT / ".git").exists():
        return ""
    return subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True).stdout.strip()


def version():
    """The release version is set by the VRX_VERSION variable (.github/workflows/release.yml), on a developer's PC by the
    last git tag, and while there are no tags, by CMakeLists.txt."""
    found = os.environ.get("VRX_VERSION") or git("describe", "--tags", "--abbrev=0", "--match", "v[0-9]*").removeprefix("v")
    if not found:
        found = re.search(r"set\(VRX_VERSION ([\d.]+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")).group(1)
    if not re.fullmatch(r"\d{1,3}\.\d{1,3}\.\d{1,3}", found):  # larger numbers do not fit into Android's versionCode
        fail(f"the version must be three numbers up to 999, for example 1.2.3, not {found}")
    return found


def commit():
    """What this is built from: "fcae7c9" or "fcae7c9, modified". Always in the log, and except in a release also after the version."""
    # The variable comes from in_wsl. The length does not depend on the git settings: the log hides 12 digits as a MAC address
    return os.environ.get("VRX_COMMIT") or git("describe", "--always", "--abbrev=7", "--dirty=, modified", "--exclude=*") or "unknown commit"


def release():
    """With the variable VRX_RELEASE=true (.github/workflows/release.yml) or in an unchanged checkout of the tag."""
    if os.environ.get("VRX_RELEASE") == "true":
        return True
    if os.environ.get("VRX_COMMIT"):  # from in_wsl, which would have said it
        return False
    return "modified" not in commit() and f"v{version()}" in git("tag", "--points-at", "HEAD").split()


def windows_installer(folder):
    """A purchased certificate: VRX_SIGN holds a command the file is appended to, for example "signtool sign /a /fd SHA256 /tr URL"."""
    sign_with = os.environ.get("VRX_SIGN")
    if sign_with:
        (folder / "driver" / "vrx-winusb.cer").unlink()  # Windows trusts such a signature even without our certificate
        for name in ("driver/vrx-winusb.cat", "vrx.exe", "vrx-cli.exe", "vrx-setup.exe", "vrxcore.dll"):
            run(*shlex.split(sign_with, posix=False), folder / name)
    # The file list: the uninstaller removes only these, so it will not touch anything else in the folder
    files = sorted(p for p in folder.rglob("*") if p.is_file())
    folders = sorted({p.parent.relative_to(folder) for p in files}, key=lambda p: (len(p.parts), p))
    put, remove = ["!macro InstallFiles"], ["!macro RemoveFiles"]
    for one in folders:
        place = "\\".join(("$INSTDIR", *one.parts))
        put.append(f'SetOutPath "{place}"')
        put += [f'File "{p}"' for p in files if p.parent == folder / one]
        remove += [f'Delete "{place}\\{p.name}"' for p in files if p.parent == folder / one]
    inner = {parent for one in folders for parent in (one, *one.parents) if parent != Path(".")}
    remove += ['RMDir "{}"'.format("\\".join(("$INSTDIR", *one.parts))) for one in sorted(inner, key=lambda p: -len(p.parts))]
    listing = WORK / "windows" / "installer.nsh"
    listing.write_text("\n".join([*put, "!macroend", *remove, "!macroend", ""]), encoding="utf-8-sig")
    out = folder.with_name(f"{PACKAGE}-windows-x64.exe")
    options = {"VERSION": version(), "SOURCE": folder, "OUT": out, "FILES": listing, **({"SIGN": sign_with} if sign_with else {})}
    run(makensis(), "-V2", "-WX", "-INPUTCHARSET", "UTF8", *(f"-D{k}={v}" for k, v in options.items()), "vrx.nsi",
        env=dict(os.environ, NSISDIR=str(TOOLS / "nsis")), cwd=ROOT / "installer" / "windows")
    return out


# --- Windows driver package -----------------------------------------------------------------------

DRIVER = ROOT / "installer" / "windows" / "driver"

# The key lives in a named Windows container only for the time of signing, then the script deletes it and checks that:
# nobody will be able to sign anything else with this certificate. The certificate stores are not changed.
# signtool does not fit here: after signing from a .pfx file it leaves a copy of the key in the user's profile.
SIGN_DRIVER = """
$ErrorActionPreference = 'Stop'
$name = 'vrx-driver-' + [Guid]::NewGuid()
$options = [Security.Cryptography.CngKeyCreationParameters]::new()
$options.Parameters.Add([Security.Cryptography.CngProperty]::new('Length', [BitConverter]::GetBytes(3072), 'None'))
$key = [Security.Cryptography.CngKey]::Create([Security.Cryptography.CngAlgorithm]::Rsa, $name, $options)
try {
    $request = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=VRX RTL8812BU driver',
        [Security.Cryptography.RSACng]::new($key), 'SHA256', [Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $usage = [Security.Cryptography.OidCollection]::new()
    [void]$usage.Add([Security.Cryptography.Oid]::new('1.3.6.1.5.5.7.3.3'))
    $request.CertificateExtensions.Add([Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new($usage, $true))
    $request.CertificateExtensions.Add([Security.Cryptography.X509Certificates.X509BasicConstraintsExtension]::new($false, $false, 0, $true))
    $now = [DateTimeOffset]::UtcNow
    $made = $request.CreateSelfSigned($now.AddDays(-1), $now.AddYears(30))
    [IO.File]::WriteAllBytes("$PWD\\vrx-winusb.cer", $made.Export('Cert'))
    $signed = Set-AuthenticodeSignature -FilePath "$PWD\\vrx-winusb.cat" -Certificate $made -HashAlgorithm SHA256
    if ($signed.SignerCertificate.Thumbprint -ne $made.Thumbprint) { throw "not signed: $($signed.StatusMessage)" }
} finally {
    $key.Delete()
}
if ([Security.Cryptography.CngKey]::Exists($name)) { throw 'the key is still there' }
"""


def adapters():
    lines = (ROOT / "core" / "source" / "adapters.txt").read_text(encoding="utf-8").splitlines()
    return [tuple(line.split()[:2]) for line in lines if line and line[0] != "#"]


def driver(_target):
    """INF, a signed catalog and the certificate. The result is kept in the project, the build takes it ready-made."""
    kits = sorted(Path(os.environ["ProgramFiles(x86)"], "Windows Kits", "10", "bin").glob("10.*/x64/makecat.exe"))
    if not kits:
        fail("the Windows SDK is needed: makecat.exe")
    old, build_number = DRIVER / "vrx-winusb.inf", 1
    if old.exists():
        build_number = 1 + int(re.search(r"DriverVer = .*\.(\d+)", old.read_text(encoding="ascii")).group(1))
    ids = [f"USB\\VID_{vid.upper()}&PID_{pid.upper()}" for vid, pid in adapters()]
    inf = (ROOT / "installer" / "windows" / "vrx-winusb.inf.in").read_text(encoding="utf-8")
    inf = "\n".join(line for line in inf.splitlines() if not line.startswith(";")).strip() + "\n"
    inf = inf.replace("@VERSION@", time.strftime("%m/%d/%Y") + f",1.0.0.{build_number}")
    inf = inf.replace("@ADAPTERS@", "\n".join(f"%Adapter% = Install, {one}" for one in ids))
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        (work / "vrx-winusb.inf").write_text(inf, encoding="ascii", newline="\r\n")
        attributes = [f"CATATTR{k}=0x10010001:HWID{k}:{one.lower()}" for k, one in enumerate(ids, 1)]
        (work / "vrx.cdf").write_text("\n".join([
            "[CatalogHeader]", "Name=vrx-winusb.cat", "PublicVersion=0x0000001", "CatalogVersion=2",
            "HashAlgorithms=SHA256", "PageHashes=false", "EncodingType=0x00010001",
            f"CATATTR{len(ids) + 1}=0x10010001:OS:_v100_X64", *attributes, "", "[CatalogFiles]",
            "<HASH>vrx-winusb.inf=vrx-winusb.inf", "<HASH>vrx-winusb.infATTR1=0x10010001:File:vrx-winusb.inf",
            "<HASH>vrx-winusb.infATTR2=0x10010001:OSAttr:2:10.0", ""]), encoding="ascii", newline="\r\n")
        run(kits[-1], "vrx.cdf", cwd=work)
        script = work / "sign.ps1"
        script.write_text(SIGN_DRIVER, encoding="ascii")
        run("powershell", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", script, cwd=work)
        DRIVER.mkdir(exist_ok=True)
        for name in ("vrx-winusb.inf", "vrx-winusb.cat", "vrx-winusb.cer"):
            shutil.copyfile(work / name, DRIVER / name)
    check_driver()
    print("Done:", DRIVER)


def check_driver():
    """The driver package is intact and knows the same adapters as the app."""
    inf, catalog = (DRIVER / "vrx-winusb.inf").read_bytes(), (DRIVER / "vrx-winusb.cat").read_bytes()
    known = {(v.lower(), p.lower()) for v, p in re.findall(r"USB\\VID_(\w{4})&PID_(\w{4})", inf.decode("ascii"))}
    if hashlib.sha256(inf).digest() not in catalog:
        fail("vrx-winusb.inf was changed after signing: python tools/dev.py driver windows")
    if known != set(adapters()):
        fail("the adapter list has changed: python tools/dev.py driver windows")


# Libraries that may be missing on the PC where we build: Qt for X11 and Wayland asks for them
DEB_KNOWN = {"libwayland-cursor.so.0": "libwayland-cursor0", "libwayland-egl.so.1": "libwayland-egl1",
             "libxcb-render.so.0": "libxcb-render0", "libxcb-shape.so.0": "libxcb-shape0", "libOpenGL.so.0": "libopengl0",
             "libxcb-cursor.so.0": "libxcb-cursor0", "libxcb-icccm.so.4": "libxcb-icccm4",
             "libxcb-image.so.0": "libxcb-image0", "libxcb-keysyms.so.1": "libxcb-keysyms1",
             "libxcb-render-util.so.0": "libxcb-render-util0", "libxcb-util.so.1": "libxcb-util1",
             "libxcb-xkb.so.1": "libxcb-xkb1", "libxkbcommon-x11.so.0": "libxkbcommon-x11-0"}


# Programs built on a newer Ubuntu may need newer ones than these: symbols that exist in 24.04, and the package that has them
DEB_BASE = {"libc6": ("GLIBC_", (2, 39), "2.39"), "libstdc++6": ("GLIBCXX_", (3, 4, 33), "14")}


def debian_depends(folder, binaries):
    """Packages the libraries come from. dpkg-shlibdeps stops if even one is missing on this PC."""
    own, needed, symbols = {p.name for p in folder.rglob("*.so*")}, set(), ""
    for p in binaries:
        if p.name == "libqgtk3.so":  # GNOME system file dialogs: the app works without GTK too
            continue
        listed = subprocess.run(["objdump", "-p", p], capture_output=True, text=True, check=True).stdout
        needed |= set(re.findall(r"NEEDED\s+(\S+)", listed))
        symbols += listed
    packages = {"pkexec", "udev"}
    for name, (prefix, known, version) in DEB_BASE.items():
        if max(tuple(map(int, v.split("."))) for v in re.findall(rf"\b{prefix}(\d[\d.]*)", symbols)) > known:
            version = subprocess.run(["dpkg-query", "-W", "-f", "${Version}", name], capture_output=True, text=True, check=True).stdout.rsplit("-", 1)[0]
        packages.add(f"{name} (>= {version})")
    for one in sorted(needed - own):
        place = next((d for d in ("/usr/lib/x86_64-linux-gnu", "/usr/lib64") if Path(d, one).exists()), None)
        if place:
            found = subprocess.run(["dpkg", "-S", f"{place}/{one}"], capture_output=True, text=True).stdout.split(":")[0]
        else:
            found = DEB_KNOWN.get(one)
        if not found:
            fail(f"unknown which Ubuntu package has {one}")
        if found not in ("libc6", "libstdc++6"):
            packages.add(found)
    return sorted(packages)


def debian_package(folder):
    """Everything in /usr/lib/vrx, while the system sees only the command, the shortcut, the udev rule and the polkit permission."""
    here, work, logo = ROOT / "installer" / "linux", WORK / "ubuntu" / "deb", ROOT / "app" / "assets" / "logo"
    shutil.rmtree(work, ignore_errors=True)
    root = work / "root"
    shutil.copytree(folder, root / "usr/lib/vrx", symlinks=True)
    for source, target in {
        here / "vrx.desktop": "usr/share/applications/vrx.desktop",
        here / "org.vrx.setup.policy": "usr/share/polkit-1/actions/org.vrx.setup.policy",
        WORK / "ubuntu" / "installer" / "60-vrx.rules": "usr/lib/udev/rules.d/60-vrx.rules",
        logo / "app.svg": "usr/share/icons/hicolor/scalable/apps/vrx.svg",
        **{logo / f"{n}.png": f"usr/share/icons/hicolor/{n}x{n}/apps/vrx.png" for n in (16, 24, 32, 48, 64, 128, 256)},
        folder / "licenses" / "README.txt": "usr/share/doc/vrx/copyright",
    }.items():
        (root / target).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, root / target)
    (root / "usr/bin").mkdir()
    (root / "usr/bin/vrx").symlink_to("../lib/vrx/bin/vrx")

    binaries = [p for p in (root / "usr/lib/vrx").rglob("*") if p.is_file() and not p.is_symlink() and p.read_bytes()[:4] == b"\x7fELF"]
    depends = debian_depends(root / "usr/lib/vrx", binaries)

    for p in root.rglob("*"):
        if not p.is_symlink():
            p.chmod(0o755 if p.is_dir() or p in binaries and p.parent.name == "bin" else 0o644)
    control = root / "DEBIAN"
    control.mkdir()
    size = sum(p.stat().st_size for p in root.rglob("*") if p.is_file() and not p.is_symlink()) // 1024
    (control / "control").write_text(f"""Package: vrx
Version: {version()}
Architecture: amd64
Maintainer: VRX <noreply@vrx.invalid>
Section: video
Priority: optional
Installed-Size: {size}
Depends: {", ".join(depends)}
Recommends: rtkit, libpulse0, libgtk-3-0t64
Description: VRX 5.8 Monitor, analog FPV video receiver
 Turns an RTL8812BU/8822B USB Wi-Fi adapter into a receiver of analog 5.8 GHz video.
""")
    sums = [f"{hashlib.md5(p.read_bytes()).hexdigest()}  {p.relative_to(root)}\n" for p in sorted((root / "usr").rglob("*")) if p.is_file() and not p.is_symlink()]
    (control / "md5sums").write_text("".join(sums))
    for name in ("postinst", "prerm"):
        shutil.copyfile(here / name, control / name)
        (control / name).chmod(0o755)
    out = folder.with_name(f"{PACKAGE}-ubuntu-x64.deb")
    run("dpkg-deb", "--root-owner-group", "-Zxz", "--build", root, out)
    return out


def disk_image(folder):
    """A .dmg with the app and a link to Applications: installing is dragging one onto the other."""
    app = folder / "VRX 5.8 Monitor.app"
    (folder / "vrx.app").rename(app)
    licenses("macos", app / "Contents" / "Resources")
    seal(app)
    (folder / "Applications").symlink_to("/Applications")
    out = folder.with_name(f"{PACKAGE}-macos-arm64.dmg")
    for attempt in range(5):  # hdiutil sometimes reports "Resource busy": the system still indexes the new files
        if attempt:
            time.sleep(5 * attempt)
        out.unlink(missing_ok=True)
        if subprocess.run(["hdiutil", "create", "-volname", "VRX 5.8 Monitor", "-srcfolder", folder, "-fs", "APFS", "-format", "ULMO", out]).returncode == 0:
            return out
    fail("hdiutil could not make the disk image")


def seal(app):
    """An ad-hoc signature, without a paid Apple account: Apple silicon does not run unsigned code. What lies inside is signed
    first: the seal of the app covers it."""
    contents = app / "Contents"
    magic = b"\xcf\xfa\xed\xfe"  # a 64-bit Mach-O
    code = [p for p in contents.rglob("*") if p.is_file() and not p.is_symlink() and p.open("rb").read(4) == magic]
    frameworks = [p for p in (contents / "Frameworks").glob("*.framework")]
    inner = [p for p in code if not any(p.is_relative_to(f) for f in frameworks) and p != contents / "MacOS" / "vrx"]
    for one in [*inner, *frameworks, app]:
        run("codesign", "--force", "--sign", "-", "--timestamp=none", one)
    run("codesign", "--verify", "--deep", "--strict", app)


def sign(apk, out, env):
    """With a test key, created once on the developer's computer. The release key signs later, in a separate job of
    .github/workflows/release.yml: the build runs third-party code, which must not see it."""
    tools, java = TOOLS / "android-sdk" / "build-tools" / "36.0.0", TOOLS / "jdk" / "bin"
    key = TEST_KEY
    secret = ["-storepass", "android", "-keypass", "android"]
    if not key.exists():
        key.parent.mkdir(exist_ok=True)
        run(java / ("keytool" + EXE), "-genkeypair", "-keystore", key, "-alias", "vrx", *secret, "-keyalg",
            "RSA", "-keysize", "2048", "-validity", "10000", "-dname", "CN=VRX test", env=env)
        print(f"Note: a new test key {key} was created. An APK with another key does not install over an installed one: to "
              "update it, copy test.keystore here from the PC where you built before")
    aligned = out.with_suffix(".aligned")
    zopfli = ["-z"] if release() else []  # 5 % smaller, but takes minutes: only for a release
    run(tools / ("zipalign" + EXE), "-f", *zopfli, "-P", "16", "4", apk, aligned, env=env)
    run(java / ("java" + EXE), "-jar", tools / "lib" / "apksigner.jar", "sign", "--ks", key, "--ks-pass",
        "pass:android", "--out", out, aligned, env=env)
    aligned.unlink()
    out.with_name(out.name + ".idsig").unlink(missing_ok=True)


def wsl_ubuntu():
    """Ubuntu in WSL, preferably 24.04. Fine if it is missing."""
    try:
        listed = subprocess.run(["wsl.exe", "--list", "--quiet"], capture_output=True)
    except FileNotFoundError:
        return None
    found = {}
    for name in listed.stdout.replace(b"\0", b"").decode("ascii", "ignore").split() if listed.returncode == 0 else ():  # UTF-16 there
        if name.startswith("Ubuntu"):
            release = subprocess.run(["wsl.exe", "-d", name, "-e", "cat", "/etc/os-release"], capture_output=True).stdout
            found.setdefault(b'VERSION_ID="24.04"' in release, name)
    return found.get(True) or found.get(False)


def in_wsl(action):
    """Ubuntu itself builds the Ubuntu package: in WSL this script sees the same project and puts the package in the same place."""
    name = wsl_ubuntu()
    if not name:
        fail("the Ubuntu package is built in WSL, and there is no Ubuntu there. Install it and run again:\n  wsl --install -d Ubuntu-24.04")
    # We pass what git knows: in WSL it may not trust a repository on a Windows drive that it considers foreign
    build_of = f"VRX_VERSION={version()}", f"VRX_COMMIT={commit()}", f"VRX_RELEASE={'true' if release() else 'false'}"
    run("wsl.exe", "-d", name, "--cd", ROOT, "-e", "env", *build_of, "python3", "tools/dev.py", action, "ubuntu")


def main():
    if HOST == "windows":
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stderr.reconfigure(encoding="utf-8")
    actions = {"setup": setup, "build": build, "test": test, "package": package, "driver": driver}
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("action", choices=actions)
    p.add_argument("target", choices=["windows", "ubuntu", "macos", "android", "android-emulator"])
    a = p.parse_args()
    if sys.version_info < (3, 10):
        fail("Python 3.10 or newer is needed")
    if (HOST == "macos") != (a.target == "macos"):
        fail("the macOS package is built only on a Mac, and a Mac builds only it")
    if platform.machine().lower() not in (("arm64",) if HOST == "macos" else ("amd64", "x86_64")):
        fail("the build is supported only on x64, for macOS only on Apple silicon")
    if a.action == "driver" and (a.target != "windows" or HOST != "windows"):
        fail("the driver package is needed only for Windows, and it can be signed only on Windows")
    if a.action == "test" and a.target.startswith("android"):
        fail("tests run on Windows, Ubuntu and macOS")
    if a.action == "test" and a.target == "windows" and HOST != "windows":
        fail("tests for Windows run only on Windows")
    if a.target == "ubuntu" and HOST == "windows":
        return in_wsl(a.action)
    actions[a.action](a.target)


if __name__ == "__main__":
    main()
