# <img src="app/assets/logo/app.svg" width="48" align="absmiddle" alt="VRX 5.8 Monitor logo">&nbsp;&nbsp;VRX 5.8 Monitor

A receiver of analog 5.8 GHz FPV video (PAL, NTSC) for Windows, Ubuntu and Android, based on a USB adapter with the [RTL8812BU](#adapters) chip. No separate video receiver or capture card is needed: the adapter delivers the raw radio signal, and the app itself restores the picture from it. The adapter's firmware is not modified.

48 channels, channel map and spectrum, auto search for the strongest signal, H.264 recording, PNG screenshots. Stack: C++20, Qt 6 Quick. License: GPL-2.0-only. Documentation: [requirements](specification/prd.md), [architecture](specification/architecture/README.md).

![VRX 5.8 Monitor main window](specification/assets/main-window.png)

## Contents

- [Adapters](#adapters)
- [Installing on Windows](#installing-on-windows)
- [Installing on Ubuntu](#installing-on-ubuntu)
- [Installing on Android](#installing-on-android)
- [Usage](#usage)
- [Troubleshooting](#troubleshooting)
- [Development environment and build](#development-environment-and-build)
- [License and third-party code](#license-and-third-party-code)

## Adapters

The app needs the raw radio signal, while an ordinary Wi-Fi adapter delivers only finished packets. The RTL8812BU has a built-in logic analyzer that records the signal straight from the ADC, and USB 3, over which this recording flows without pauses: up to 40 MS/s, that is a band of ~40 MHz, while the video signal takes 15–20 MHz. Chips with similar names are not suitable: the RTL8812AU lacks the required block, and in the tests of the [waybeam-sdr](https://github.com/snokvist/waybeam-sdr) project the RTL8812CU and RTL8812EU worked only over USB 2, where the band is too narrow.

| Adapter | USB ID | Works |
|---|---|---|
| TP-Link Archer T3U Plus | `2357:0138` | yes, tested |
| TP-Link Archer T5U Plus | `2357:0116` | should work, the same chip |
| TP-Link Archer T4U v3 | `2357:0115` | should work, the same chip |
| TP-Link Archer T3U | `2357:012d` | should work, the same chip |
| Others with Realtek's own ID, e.g. Cudy AC1300 | `0bda:b812` | should work, the same chip |

The USB ID is what matters, not the name: revisions with different chips are sold under the same name. For example, the Archer T4U v1 (`2357:0101`) and v2 (`2357:010d`) have the RTL8812AU and do not work. The app does not see an adapter with another ID. Where to find the ID:

- **Windows:** Device Manager → the adapter → Properties → Details → Hardware Ids. For the T3U Plus it is `USB\VID_2357&PID_0138`.
- **Ubuntu:** the `lsusb` command.

A USB 3 port is mandatory: the adapter sends up to 320 MB/s, while USB 2 carries at most 60 MB/s. It is better to plug the adapter straight into the port, without a hub.

## Installing on Windows

Requirements: Windows 10 1809+ or Windows 11, x64, a CPU with AVX2, a USB 3 port.

1. Run `vrx-5.8-monitor-windows-x64.exe`. The installer has no purchased signature: if SmartScreen stops it, choose More info → Run anyway.
2. On the “Adapter driver” page leave “Install the driver” selected. The adapters [on the list](#adapters) will switch to WinUSB and will not work as Wi-Fi, and the VRX certificate will become trusted on this PC.
3. Plug the adapter into a USB 3 port.
4. Start VRX 5.8 Monitor from the Start menu.

Without dialogs: `vrx-5.8-monitor-windows-x64.exe /S`, together with the driver `/S /DRIVER`.

Settings are stored in `%LOCALAPPDATA%\VRX\settings.ini`, separately for each Windows user. They stay after uninstalling.

Uninstalling: Settings → Apps → VRX 5.8 Monitor. The driver and the certificate are removed, and the adapter works as Wi-Fi again.

## Installing on Ubuntu

Requirements: Ubuntu 24.04+ x64, a CPU with AVX2, a USB 3 port.

1. Install the package:

   ```sh
   sudo apt install ./vrx-5.8-monitor-ubuntu-x64.deb
   ```

2. Plug the adapter into a USB 3 port.
3. Start VRX 5.8 Monitor from the applications menu or with the `vrx` command.
4. Press “Allow” and enter the password. The app will create the file `/etc/modprobe.d/vrx.conf`, and the Wi-Fi driver will no longer take the adapters [on the list](#adapters). They will not work as Wi-Fi; other Wi-Fi adapters are not affected.

Settings are stored in `~/.config/VRX/settings.ini`, separately for each user. They stay after uninstalling.

Uninstalling: `sudo apt remove vrx`. The file `/etc/modprobe.d/vrx.conf` is removed too, and the adapter works as Wi-Fi again.

## Installing on Android

Requirements: Android 9+, arm64, USB 3 both in the device and in the USB-C converter.

1. Install the APK: open the file on the device and allow installation from this source, or run

   ```sh
   adb install -r vrx-5.8-monitor-android-arm64.apk
   ```

2. Plug in the adapter and allow access to it in the system window.
3. Start VRX 5.8 Monitor if the system has not opened it by itself.

Settings are stored in the app's internal storage, `/data/data/org.vrx.app/files/settings/settings.ini`. File managers do not see this file, and it is deleted together with the app.

Where videos and screenshots are saved:

- **By default:** `Movies/VRX` and `Pictures/VRX`. On Android 9 and 10 it is the app's folder `Android/data/org.vrx.app/files`, which is deleted together with the app.
- **In the gallery** they are in the `VRX` album. Google Photos keeps it under Collections → On this device, not among the camera's photos.
- **Another folder,** also on an SD card: Settings → Recording → Video or Screenshots.
- **System limitation:** since Android 11 the root of the storage or SD card, `Download` itself and `Android` cannot be chosen. A nested folder, for example `Download/VRX`, is fine.
- **The folder rows are inactive** if the device has no system window for choosing a folder. The default folders are used then.

## Usage

On first launch the app looks for the strongest transmitter by itself; after that it opens on the last channel. The language is changed in Settings → Language.

| Action | Key |
|---|---|
| Map of 48 channels | C |
| Spectrum | G |
| Turn auto search on or off | A |
| Start or stop recording | R |
| Screenshot | S |
| Full screen | F, F11 or a double click on the video |
| Show or hide the indicators beside the picture | I |
| Previous or next found transmitter | ↑ ↓ |
| Close the map or settings, exit full screen | Esc |

The letter keys also work in the Ukrainian keyboard layout. The same actions are available from the bottom bar and the channel map, so no keyboard is needed on Android.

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
| The adapter runs as USB 2 | Unplug the adapter for 10 s and plug it into a USB 3 port without a hub. Android: use a converter with USB 3 |
| The adapter is busy | Close the other program that receives video through it |
| The adapter does not respond | Unplug the adapter for 10 s and plug it in again. If that does not help, try another USB 3 port; on Android restart the device |
| No signal | Check that the VTX is on and start auto search |
| Digital video | The app receives only analog video |
| USB losses | Settings → Diagnostics → Check the port, it takes about 20 s. If the port is not good enough, use another one |
| The processor can't keep up | Turn off what the message advises: pre-recording or “Weak signal”. Close other programs |

If the problem remains, save the log: Settings → Diagnostics → Save the log, on Android Share the log. It is one file without personal data.

## Development environment and build

All packages can be built on both Windows and Ubuntu:

| Target | On Windows | On Ubuntu | Result |
|---|---|---|---|
| Windows x64 | `build-windows.cmd` | `bash build-windows.sh` | `build/windows/vrx-5.8-monitor-windows-x64.exe` |
| Ubuntu x64 | `build-ubuntu.cmd` (in WSL) | `bash build-ubuntu.sh` | `build/ubuntu/vrx-5.8-monitor-ubuntu-x64.deb` |
| Android arm64 | `build-android.cmd` | `bash build-android.sh` | `build/android/vrx-5.8-monitor-android-arm64.apk` |

What is needed:

- **Windows x64:** Python 3.10+ and Git. For the Ubuntu package also Ubuntu 24.04 in WSL (`wsl --install -d Ubuntu-24.04`) with the packages below installed in it.
- **Ubuntu 24.04 x64:** the packages

  ```sh
  sudo apt install git g++ make nasm libgl-dev libxkbcommon-dev zlib1g-dev
  ```

The first build downloads the rest (Qt, compilers, JDK, third-party code) into `.tools` and `third_party`. All three packages need ~11 GB of disk space. Intermediate files: `.build`.

- **A newer Ubuntu:** a `.deb` built on it may not install on 24.04.
- **Another PC:** the APK is signed with the test key `.tools/test.keystore`, which the first build creates. An APK with another key will not install over an installed one, so the key has to be copied. The APK from Releases has its own key: uninstall your own build before installing it.

Separate steps (`python3` on Ubuntu):

```sh
python tools/dev.py setup windows              # only download the dependencies
python tools/dev.py build windows              # development version: with the simulator and tests, in .build/windows-dev
python tools/dev.py test windows               # build it and run the tests (only on Windows); also available for ubuntu
python tools/dev.py package android-emulator   # APK for the x86_64 emulator, also with the simulator
```

The simulator exists only in the development version. The packages made by `build-*` do not have it.

Environment checks: `tests\env\windows\*.cmd`, `tests/env/ubuntu/*.sh`. They do not change the system.

| Check | What it checks | What it needs |
|---|---|---|
| `build-tools` | Whether the PC is ready for building | – |
| `computer` | CPU, GPU and encoder speed | The development version: `dev.py build` |
| `adapter` | Driver or access, USB 3 port, losses | VRX, the adapter |
| `picture` | Reception, latency, losses | VRX, the adapter, a powered VTX |

### Releases

GitHub Actions builds the packages, runs the tests and publishes them on the [Releases](https://github.com/solomai/VRX-5.8-Monitor/releases) page. Only the latest version is kept there. Pushing a tag starts both the build and the publication:

```sh
git tag v0.1.0
git push origin v0.1.0
```

- **The tag** is `vX.Y.Z`, each number up to 999, otherwise the release stops. It marks the current local commit, so push that commit to `main` first.
- **Without choosing the number:** Actions → Release → Run workflow → `patch`, `minor` or `major`, and the workflow creates the tag itself. `build-only` builds without a release.
- **A failed build** publishes nothing. Re-run failed jobs, or fix the error and push the next tag.

Details: [Release](specification/architecture/README.md#release).

## License and third-party code

The project is distributed under the GPL-2.0-only license, full text: [LICENSE](LICENSE). © 2026 Andrii Solomai, developed with the help of Claude Code (Opus 5.6).

The app relies on third-party open source code: waybeam-sdr, devourer and libusb for reception from the adapter, FFmpeg with encoders for video recording, zlib for screenshots, Qt 6 for the interface. waybeam-sdr and devourer are licensed under GPL-2.0-only, so it applies to the whole project. The license, systems and purpose of each module: [Third-party code](third_party/README.md).
