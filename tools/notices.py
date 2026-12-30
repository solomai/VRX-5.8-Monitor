# SPDX-License-Identifier: GPL-2.0-only
"""Licenses of everything that goes into the package: texts, authors and where to get the source code. Called by dev.py package."""
import json
import re
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TEXTS = ROOT / "installer" / "licenses"  # standard texts from the SPDX list
HOME = "https://github.com/solomai/VRX-5.8-Monitor"
OURS = {"GPL-2.0-only", "GPL-2.0-or-later"}  # where there is a choice, we take GPL-2.0, as the app itself does
SKIP = re.compile(r"(Test|Bootstrap|QSQLite|FreetypePrivate|HarfbuzzPrivate|Platform_)")  # does not get into the package


def qt(folder, version):
    """Third-party code inside Qt: Qt itself gives the list in its SBOM files."""
    parts, needed, own = [], set(), {}
    for module in ("qtbase", "qtdeclarative", "qtsvg"):
        bill = json.loads((folder / "sbom" / f"{module}-{version}.spdx.json").read_text(encoding="utf-8"))
        own.update({t["licenseId"]: t["extractedText"] for t in bill.get("hasExtractedLicensingInfos", ())})
        for p in bill["packages"]:
            if SKIP.match(p["name"]) or not ("_Attribution_" in p["name"] or p["name"].startswith("Bundled")):
                continue
            licence = p["licenseConcluded"]
            ids = set(re.findall(r"[\w.+-]+", licence)) - {"AND", "OR", "WITH"}
            if not ids & OURS:
                needed |= ids
            name = re.sub(r"^(\w+_Attribution_|Bundled)", "", p["name"])
            entry = f"{name} {p.get('versionInfo', '')}\n  License: {licence}\n" + \
                "".join(f"  {line.strip()}\n" for line in p.get("copyrightText", "").splitlines() if line.strip())
            if entry not in parts:
                parts.append(entry)
    out = [f"Qt {version}, https://www.qt.io, used under GPL-2.0-only: see GPL-2.0.txt.\n"
           "Copyright (C) The Qt Company Ltd. and other contributors.\n\nQt contains third-party code:\n", *parts]
    for one in sorted(needed):
        text = own.get(one) or (TEXTS / f"{one}.txt").read_text(encoding="utf-8")
        out.append(f"{'=' * 80}\n{one}\n{'=' * 80}\n{text.strip()}\n")
    return "\n".join(out)


def make(folder, target, version, qt_folder, codecs):
    """Makes the licenses folder. On PC it lies next to the program, on macOS and Android inside the app."""
    pins = json.loads((ROOT / "tools" / "pins.json").read_text(encoding="utf-8"))
    sources, third = pins["sources"], ROOT / "third_party"
    qt_version = next((qt_folder / "sbom").glob("qtsvg-*.spdx.json")).name.split("-")[1].removesuffix(".spdx.json")
    android = target.startswith("android")
    shutil.rmtree(folder, ignore_errors=True)
    shutil.copytree(codecs / "licenses", folder)
    for source, name in {
        third / "waybeam-sdr" / "external" / "devourer" / "LICENSE": "GPL-2.0",
        third / "libusb" / "COPYING": "libusb",
        third / "zlib" / "LICENSE": "zlib",
        ROOT / "app" / "assets" / "fonts" / "LICENSE.txt": "Inter",
        ROOT / "app" / "assets" / "icons" / "LICENSE.txt": "Lucide",
        TEXTS / "Realtek-firmware.txt": "Realtek-firmware",  # the chip program that devourer loads into the adapter
    }.items():
        shutil.copyfile(source, folder / f"{name}.txt")
    (folder / "Qt.txt").write_text(qt(qt_folder, qt_version), encoding="utf-8", newline="\n")

    def standard(name, about, *texts):
        parts = [about, *((TEXTS / f"{one}.txt").read_text(encoding="utf-8").strip() for one in texts)]
        (folder / f"{name}.txt").write_text("\n\n".join(parts) + "\n", encoding="utf-8", newline="\n")
    if target not in ("ubuntu", "macos"):  # there the C++ library is the system one
        files = "libc++_shared.so" if android else "libc++.dll, libunwind.dll"
        standard("LLVM", f"{files}: The LLVM Project, https://llvm.org", "Apache-2.0", "LLVM-exception")
    if android:
        standard("AndroidX-Kotlin", "AndroidX (androidx.core and the libraries it needs): Copyright The Android Open Source Project, "
                 "https://github.com/androidx/androidx\nKotlin standard library and coroutines: Copyright JetBrains s.r.o. and contributors, "
                 "https://github.com/JetBrains/kotlin, https://github.com/Kotlin/kotlinx.coroutines", "Apache-2.0")
    for library in folder.parent.glob("lib/libicudata.so.*"):  # Ubuntu: the ICU Qt was built with
        standard("ICU", f"ICU {library.name.split('.so.')[1]}, https://icu.unicode.org", "Unicode-DFS-2016")
    if android:  # the phone itself provides the encoders
        sources = {name: sources[name] for name in ("waybeam-sdr", "libusb", "ffmpeg", "zlib")}
    if target == "macos":  # hardware encoding through the system itself
        sources = {name: sources[name] for name in ("waybeam-sdr", "libusb", "ffmpeg", "x264", "zlib")}
    lines = [f"VRX 5.8 Monitor {version}", f"Source code: {HOME}", "",
             "VRX is free software under the GNU General Public License, version 2 only: see GPL-2.0.txt.",
             "It comes with ABSOLUTELY NO WARRANTY.", "", "Built from these sources:", ""]
    lines += [f"{name}: {pin['git']} {pin['commit']}" for name, pin in sources.items()]
    lines += [f"Qt: https://download.qt.io/official_releases/qt/{qt_version.rsplit('.', 1)[0]}/{qt_version}/single/",
              "", "waybeam-sdr and devourer are GPL-2.0-only. The firmware of the adapter's chip belongs to Realtek: see Realtek-firmware.txt.",
              "Texts of the other licenses are in this folder."]
    (folder / "README.txt").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
