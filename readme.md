# <img src="app/assets/logo/app.svg" width="48" align="absmiddle" alt="VRX 5.8 Monitor logo">&nbsp;&nbsp;VRX 5.8 Monitor

A receiver of analog 5.8 GHz FPV video (PAL, NTSC) for Windows, Ubuntu, Android and macOS, based on a USB adapter with the [RTL8812BU/8822B](#adapters) chip. No separate video receiver or capture card is needed: the adapter delivers the raw radio signal, and the app itself restores the picture from it. The adapter's firmware is not modified.

48 channels, channel map and spectrum, auto search for the strongest signal, H.264 recording, PNG screenshots.

Filters clean the picture: a comb filter removes colored fringes around the OSD letters, others reduce noise, remove specks, restore broken lines and pull a weak signal out of the noise. Enhancements smooth diagonals, show motion without a break and set the black and white levels automatically.

Stack: C++20, Qt 6 Quick.

**Download the latest version from [GitHub Releases](https://github.com/solomai/VRX-5.8-Monitor/releases):**

- [Windows 10+](https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/vrx-5.8-monitor-windows-x64.exe) (`.exe`)
- [Ubuntu 24.04+](https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/vrx-5.8-monitor-ubuntu-x64.deb) (`.deb`)
- [Android 9+](https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/vrx-5.8-monitor-android-arm64.apk) (`.apk`)
- [macOS 14.4+](https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/vrx-5.8-monitor-macos-arm64.dmg) (`.dmg`)

![VRX 5.8 Monitor main window](specification/assets/main-window.png)

## Contents

- [Adapters](#adapters)
- [Installing on Windows](#installing-on-windows)
- [Installing on Ubuntu](#installing-on-ubuntu)
- [Installing on Android](#installing-on-android)
- [Installing on macOS](#installing-on-macos)
- [Usage](#usage)
- [Troubleshooting](#troubleshooting)
- [Development environment and build](#development-environment-and-build)
- [Releases](#releases)
- [Documentation](#documentation)
- [License and third-party code](#license-and-third-party-code)

## Adapters

You need a USB 3 adapter with the RTL8812BU/8822B chip. It can hand over the raw radio signal, while an ordinary Wi-Fi adapter gives only finished packets. These adapters receive analog video:

- **TP-Link Archer T3U Plus** (`2357:0138`): VRX is developed and tested on it
- **TP-Link Archer T3U** (`2357:012d`)
- **TP-Link Archer T4U v3** (`2357:0115`), but not v1 or v2: they have another chip
- **TP-Link Archer T5U Plus** (`2357:0116`)
- **Cudy AC1300** and others with Realtek's own ID (`0bda:b812`)

**If VRX does not see the adapter,** check its USB ID: the same name can hide another chip, and VRX works only with the IDs above. On Windows: Device Manager → the adapter → Properties → Details → Hardware Ids. On Ubuntu: `lsusb`.

**Not suitable:** adapters with built-in Bluetooth or with the RTL8812AU, RTL8812CU or RTL8812EU chip ([why](specification/constraints.md#chip-and-adapter)).

**Plug the adapter straight into a USB 3 port,** without a hub. USB 2 is too slow for the raw signal.

## Installing on Windows

You need Windows 10 (1809 or newer) or 11, a 4th generation or newer Intel Core or an AMD Ryzen (any x64 processor with AVX2 will do), and a USB 3 port.

1. Download [`vrx-5.8-monitor-windows-x64.exe`](https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/vrx-5.8-monitor-windows-x64.exe) and run it. If SmartScreen stops it, choose More info → Run anyway: the installer has no purchased signature.
2. Leave “Install the driver” selected.
3. Plug the adapter into a USB 3 port and start VRX 5.8 Monitor.

**The adapter no longer works as Wi-Fi.** To bring Wi-Fi back, uninstall VRX in Settings → Apps. Your settings and recordings stay.

<img src="specification/assets/windows-settings.png" width="640" alt="VRX 5.8 Monitor on Windows: the settings are open, no signal on R8">

## Installing on Ubuntu

You need Ubuntu 24.04 or newer, a 4th generation or newer Intel Core or an AMD Ryzen (any x64 processor with AVX2 will do), and a USB 3 port.

1. Download [`vrx-5.8-monitor-ubuntu-x64.deb`](https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/vrx-5.8-monitor-ubuntu-x64.deb) and install it from the folder it is in:

   ```sh
   sudo apt install ./vrx-5.8-monitor-ubuntu-x64.deb
   ```

2. Plug the adapter into a USB 3 port and start VRX 5.8 Monitor.
3. Press “Allow” and enter your password. This is needed only once.

**The adapter no longer works as Wi-Fi,** other Wi-Fi adapters are not affected. To bring Wi-Fi back, run `sudo apt remove vrx`. Your settings and recordings stay.

<img src="specification/assets/ubuntu-channel-map.png" width="640" alt="VRX 5.8 Monitor on Ubuntu: the channel map with a transmitter on R8 and Wi-Fi networks">

## Installing on Android

You need Android 9 or newer and a 64-bit ARM device with USB 3.

**If the phone has USB-C and the adapter has a USB-A plug,** connect them with a USB-A to USB-C converter. It must support USB 3.x: many converters carry only USB 2, and VRX receives no video through them.

<img src="specification/assets/android-adapter.jpg" width="640" alt="A Wi-Fi adapter with a USB-A plug connected to a phone through a USB-A to USB-C converter, VRX shows the spectrum">

1. On the device, download [`vrx-5.8-monitor-android-arm64.apk`](https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/vrx-5.8-monitor-android-arm64.apk) and open it. Android may ask you to allow installation from this source.
2. Plug in the adapter, allow access to it and start VRX 5.8 Monitor.

Or install it from a PC: `adb install -r vrx-5.8-monitor-android-arm64.apk`.

**Videos and screenshots** are in the gallery, in the `VRX` album. In Google Photos: Collections → On this device. To save them elsewhere, for example on an SD card, choose a folder in Settings → Recording. Android does not allow `Download` itself, but a folder inside it is fine.

**Android 9 and 10:** by default the files are not in the gallery but in `Android/data/org.vrx.app/files`, and they are deleted together with the app. Copy them before uninstalling.

## Installing on macOS

You need a Mac with an M1 or newer processor and macOS 14.4 or newer.

1. Download [`vrx-5.8-monitor-macos-arm64.dmg`](https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/vrx-5.8-monitor-macos-arm64.dmg), open it and drag VRX 5.8 Monitor to Applications.
2. Start VRX 5.8 Monitor. The first time macOS stops it, because the app has no purchased signature: choose System Settings → Privacy & Security → Open Anyway.
3. Plug the adapter into a USB 3 port. No driver is needed. If the Mac has only USB-C ports and the adapter has a USB-A plug, connect them with a converter that supports USB 3.x.

**Reception on a Mac has not been tested yet:** so far only the app itself has been checked, without an adapter.

## Usage

On first launch the app looks for the strongest transmitter by itself; after that it opens on the last channel. The language is changed in Settings → Language.

| Action | Key |
|---|---|
| Map of 48 channels | C |
| Spectrum | G |
| Turn auto search on or off | A |
| Start or stop recording | R |
| Screenshot | S |
| Full screen | F, F11 (not on a Mac) or a double click on the video |
| Show or hide the indicators beside the picture | I |
| Previous or next found transmitter | ↑ ↓ |
| Close the map or settings, exit full screen | Esc |

The letter keys also work in the Ukrainian keyboard layout. No keyboard is needed on Android: the same actions are on the bottom bar and the channel map, and the indicators are in Settings → Indicators.

- **Channel map and spectrum.** Tap a channel or a signal to go to it. While the map is open, the video is paused, and recording stops and is saved.
- **Auto search.** Every 30 s (the interval is changed in the settings) it scans all channels and goes to a transmitter that is stronger by at least 6 dB. During a scan the picture freezes. While recording, auto search is paused.
- **Files.** MP4 videos and PNG screenshots are saved in `VRX` folders among the user's videos and pictures. Other folders, separately for videos and for screenshots, are chosen in Settings → Recording. Only [Android](#installing-on-android) has limitations.

## Troubleshooting

| Message | What to do |
|---|---|
| Connect the adapter | Plug the adapter into a USB 3 port. If it is already plugged in, check its USB ID [against the list](#adapters) |
| Driver needed | Windows: press “Install” |
| No access to the adapter | Ubuntu: press “Allow” and enter the password. Android: allow access in the system window |
| Reconnect the adapter | Unplug the adapter for 10 s and plug it in again. If that does not help, restart the PC |
| The adapter runs as USB 2 | Unplug the adapter for 10 s and plug it into a USB 3 port without a hub. Android, Mac: use a converter with USB 3 |
| The adapter is busy | Close the other program that receives video through it |
| The adapter does not respond | Unplug the adapter for 10 s and plug it in again. If that does not help, try another USB 3 port; on Android restart the device |
| No signal | Check that the VTX is on and start auto search |
| Digital video | The app receives only analog video |
| USB losses | Settings → Diagnostics → Check the port, it takes about 20 s. If the port is not good enough, use another one |
| The processor can't keep up | Turn off what the message advises: pre-recording or “Weak signal”. Close other programs |

If the problem remains, save the log: Settings → Diagnostics → Save the log, on Android Share the log. It is one file without personal data.

## Development environment and build

### Preparing the PC

You need an x64 PC and up to 11 GB of disk space: that is enough for the Windows, Ubuntu and Android packages. The macOS package needs a Mac.

- **Windows:** Python 3.10+ and [Git](https://git-scm.com/downloads/win).
- **Ubuntu 24.04:**

  ```sh
  sudo apt install git g++ make nasm libgl-dev libxkbcommon-dev zlib1g-dev
  ```

- **macOS:** an M1 or newer processor, Apple's compiler (`xcode-select --install`) and [Python 3.10+](https://www.python.org/downloads/macos/). After installing Python, run `Install Certificates.command` from its folder in Applications once.

Then get the code:

```sh
git clone https://github.com/solomai/VRX-5.8-Monitor
cd VRX-5.8-Monitor
```

The scripts download the rest themselves on the first run: Qt, compilers, JDK, third-party code. It all stays in the project folder, or in `~/.cache/vrx` if you build in WSL from a Windows drive, so the system does not change. To see whether the PC is ready, run `tests\env\windows\build-tools.cmd` or `bash tests/env/ubuntu/build-tools.sh`.

### Building the packages

Each package has its own script. It does everything and leaves one ready file:

| Target | On Windows | On Ubuntu | On a Mac | Result |
|---|---|---|---|---|
| Windows x64 | `build-windows.cmd` | `bash build-windows.sh` | – | `build/windows/vrx-5.8-monitor-windows-x64.exe` |
| Ubuntu x64 | `build-ubuntu.cmd` (in WSL) | `bash build-ubuntu.sh` | – | `build/ubuntu/vrx-5.8-monitor-ubuntu-x64.deb` |
| Android arm64 | `build-android.cmd` | `bash build-android.sh` | – | `build/android/vrx-5.8-monitor-android-arm64.apk` |
| macOS arm64 | – | – | `bash build-macos.sh` | `build/macos/vrx-5.8-monitor-macos-arm64.dmg` |

**The Ubuntu package on Windows** is built in WSL: run `wsl --install -d Ubuntu-24.04` and install the Ubuntu packages above in it.

**Your own APK** is signed with a different key than the one from Releases. Uninstall one before installing the other.

### Development and debugging

The development version has a simulator of a video transmitter, so you need neither the adapter nor a drone. Run the commands in the project folder.

Windows, PowerShell:

```powershell
python tools/dev.py setup windows    # once: downloads the tools, the debugger too
$t = "$PWD\.tools"
$env:PATH = "$t\cmake\bin;$t\ninja;$t\llvm-mingw\bin;$t\llvm-mingw\x86_64-w64-mingw32\bin;$t\qt\bin;$env:PATH"

cmake --preset windows -B .build/windows-debug -DVRX_DEV=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build .build/windows-debug
lldb .build/windows-debug/bin/vrx.exe -- --sim
```

Ubuntu:

```sh
sudo apt install gdb
python3 tools/dev.py setup ubuntu    # once: downloads the tools
export PATH="$PWD/.tools/cmake/bin:$PWD/.tools/ninja:$PATH"

cmake --preset ubuntu -B .build/ubuntu-debug -DVRX_DEV=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build .build/ubuntu-debug
gdb --args .build/ubuntu-debug/app/vrx --sim
```

- **With the real adapter:** the same without `--sim`. On Ubuntu, first install the `.deb` package and press “Allow” in the installed app: only the package gives access to the adapter.
- **Without a debugger:** run `.build/windows-debug/bin/vrx.exe --sim` or `.build/ubuntu-debug/app/vrx --sim` in the same terminal. On Windows the app finds the Qt libraries only through this `PATH`.
- **On a Mac:** `python3 tools/dev.py setup macos` once, `python3 tools/dev.py build macos`, then `.build/macos-dev/app/vrx.app/Contents/MacOS/vrx --sim`.
- **Unit tests:** `python tools/dev.py test windows`, `python3 tools/dev.py test ubuntu` or `python3 tools/dev.py test macos`. They need no hardware.
- **Android emulator:** `python tools/dev.py package android-emulator` builds an APK with the simulator.
- **Log:** `%LOCALAPPDATA%\VRX\log`, `~/.local/share/VRX/log` or, on a Mac, `~/Library/Application Support/VRX/log`. [What to look for in it](specification/architecture/README.md#log).

### Checking the hardware

`tests\env\windows\*.cmd` and `tests/env/ubuntu/*.sh` tell whether this PC and adapter are good enough. They do not change the system.

| Check | What it checks | What it needs |
|---|---|---|
| `computer` | CPU, GPU and encoder speed | The development version: `dev.py build` |
| `adapter` | Driver or access, USB 3 port, losses | VRX, the adapter |
| `picture` | Reception, latency, losses | VRX, the adapter, a powered VTX |

## Releases

The [Releases](https://github.com/solomai/VRX-5.8-Monitor/releases) page holds only the latest version. GitHub Actions builds the packages from scratch and publishes them only if the tests pass and every package is built.

A new release: Actions → Release → Run workflow → `patch`, `minor` or `major`. `build-only` checks the build and publishes nothing. Details: [Release](specification/architecture/README.md#release).

## Documentation

- [Requirements](specification/prd.md)
- [Architecture](specification/architecture/README.md)

## License and third-party code

The project is distributed under the GPL-2.0-only license, full text: [LICENSE](LICENSE). © 2026 Andrii Solomai, developed with the help of Claude Code (Opus 5.6).

The app relies on third-party open source code: waybeam-sdr, devourer and libusb for reception from the adapter, FFmpeg with encoders for video recording, zlib for screenshots, Qt 6 for the interface. waybeam-sdr and devourer are licensed under GPL-2.0-only, so it applies to the whole project. The license, systems and purpose of each module: [Third-party code](third_party/README.md).
