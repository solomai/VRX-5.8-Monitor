# Technical constraints

External facts that the [requirements](prd.md) and the [architecture](architecture/README.md) depend on. Numbers without a reference to another project were measured on a T3U Plus and a PC with an i7-11700K.

## Chip and adapter

- **The adapter does not work as Wi-Fi.** The logic analyzer of the RTL8822B (the RTL8812BU die) writes ADC samples to a ring buffer, and a [program in the chip's RAM](firmware/stream8822b.md) sends them over USB. The firmware is not modified: everything resets when power is removed.
- **Only the RTL8812BU is suitable.** The RTL8812AU lacks the required block; the 8812CU and 8812EU work only over USB 2 in a narrow band. An untested candidate for replacement: MT7921AU.
- **The T3U Plus has two receivers but one external antenna.** Combining the receivers reduces noise but helps less against fading than spaced antennas do, as on the T4U.

## USB

| Rate | Stream | Suitability |
|---|---|---|
| 40 MS/s | ~320 MB/s | Analog, scanning |
| 20 MS/s | ~160 MB/s | Analog; the band is too narrow for scanning |
| 5 MS/s, USB 2 | ~40 MB/s | Not supported: in fpvDROID this gives only a black-and-white picture |

- **The chip buffer holds less than 0.5 ms.** The host has to read data without pauses, while a thread pause on Windows can reach 15.6 ms. Hence the long USB transfer queue, the high thread priority, and a Q2 limit of 30 ms and not less.
- **The adapter always starts in USB 2.** After switching it reappears on the bus; after PC sleep everything starts over.
- **Stream hangs depend on the port.** wifi-sdr on one PC: 9 hangs in 240 s on one port and none on the next one.
- **No default rate is best for everyone.** PlayRX and PitScope recommend 20 MS/s for Windows, while fpv-display hangs more often at 20 than at 40. That is why there is an Auto mode (N3).

## Radio environment

- **48 channels occupy 47 frequencies,** 25 of the 46 gaps between them are narrower than 10 MHz, and a transmitter takes 15–20 MHz. So one VTX is visible on several channels: R5 (5806) is also heard on 5800, 5805 and 5809.
- **The line period,** 63.55 µs in NTSC and 64 µs in PAL, confirms video more reliably than full sync.
- **Wi-Fi** transmits in bursts, its level swings by 4–45 dB, a VTX's only by ~1.3 dB. An idle access point sends a beacon once every 102.4 ms, in a 20 MHz band.
- **Interference.** A strong transmitter outside the band produces 4–7 dB bursts on all frequencies at once. The PC raises the noise by 4–5 dB for ~2 ms every 16.6 ms.
- **Fading.** At 90 km/h a drone covers half a wavelength in 1 ms: the level can drop and recover within that time.
- **6 dB** correspond to half the distance at the same power. The strongest transmitter is not always the nearest: 800 mW twice as far away is ~9 dB stronger than 25 mW.

## Operating systems

**Windows**

- The WinUSB driver is needed instead of the Wi-Fi one. After switching USB 2 → 3, Windows selects the driver again and may bring back Realtek's, so Zadig is unreliable, and our INF has `FeatureScore = 0x80`.
- UsbDk breaks the switch to USB 3.
- 40 MS/s needs the `RAW_IO` mode, available in libusb since 1.0.30.
- Without a purchased certificate Defender may block the installer, [as with PlayRX](https://github.com/scerstt/PlayRX/issues/11).

**Ubuntu**

- The `rtw88_8822bu` and `88x2bu` modules take the adapter but also serve other devices, so `blacklist` is not suitable.
- The core is built with GCC 13, the default in 24.04. Not tested on 22.04.

**Android**

- A phone with USB 3 and a USB-C converter with USB 3 lines are needed.
- fpvDROID has a [report of dropouts](https://github.com/Auburn/fpvDROID/issues/115) on the T3U Plus every 15–30 s, cause not established.

**arm64 PCs, phase 2**

- **Windows does not accept a self-signed driver** ([libwdi #289](https://github.com/pbatard/libwdi/issues/289)). Options: signing through Microsoft or the WinUSB driver built into Windows; neither has been tested on the T3U Plus.
- **Qt for Windows arm64** is available only for MSVC. The core is built separately with Clang and connects to the UI over the C ABI.
- **Ubuntu:** the setup is the same as on x64. Snapdragon X laptops are supported [with flaws](https://www.phoronix.com/review/ubuntu-2604-snapdragon-x-elite).

## CPU

| Platform | Data from other projects |
|---|---|
| Intel N100 | Snowcatcher works; failures are possible after 30 s because of the power limit |
| Cortex-A75, a 2018 phone | fpvDROID, 40 MS/s, two antennas: 0.8 core, 1.2 on a very weak signal |
| Raspberry Pi 5 | Snowcatcher with one antenna: 1.28× real time, borderline |
| Raspberry Pi 4 | Snowcatcher: too slow |

Our own load: [measurements](architecture/README.md#cpu-load).

## Codecs

- **Bitrate, not constant quality** (D7). x264 at CRF 23 gives 1.5 Mb/s on a clean picture, 41 on a noisy one and 56 on “snow”.
- **8 Mb/s by default.** A clean picture needs only 2 Mb/s (VMAF 99.8), while on a noisy one x264 gives 59, 64 and 70 at 2, 4 and 8 Mb/s, and NVENC 66, 73 and 80. H.265 is not always better on a noisy picture, so the levels are the same for both codecs.
- **H.265** in software costs three times as much as H.264, and some players cannot open it. That is why H.264 is the default.
- **FAT32** does not accept files of 4 GB and larger: at 8 Mb/s that is a little over an hour (D8).

## Licenses

- **GPL-2.0-only** for the whole product: that is the license of `wifi-sdr` and `devourer`.
- **Incompatible with it** are GPL-3.0 and, [according to the FSF](https://www.apache.org/licenses/GPL-compatibility.html), Apache-2.0. So we do not take Aviateur code, the Qt Graphs and Qt Virtual Keyboard modules, Material Symbols icons or prebuilt FFmpeg. We build our own FFmpeg without `--enable-version3`. In the APK only AndroidX and Kotlin are under Apache-2.0; the Qt template brings them in.
- **The Realtek firmware** is distributed unmodified together with the text of its license.
- **H.264 and H.265 patents:** FFmpeg [gives no guarantees](https://ffmpeg.org/legal.html).

## HDZero

An optional intention: there are no decisions and no code, further analysis comes first.

What is known:

- The signal takes ~27 MHz, ~17 MHz in the 540p60 mode. It needs 40 MS/s; there is no fallback to 20.
- Other projects decode 720p60, 960×720p60, 540p90, 540p60 and 1080p30; they do not decode 720p50, 720p30 or 1080p24. PitScope has tested only 720p60 on air, for about a minute. The decoder takes roughly one PC core.
- The Divimath codec is not publicly documented. The founder of HDZero contacted the authors of [kepyur](https://github.com/gilankpam/kepyur/issues/15) and [fpvDROID](https://github.com/Auburn/fpvDROID/issues/116), after which kepyur removed the support; no reason was given publicly.
- Google Play [forbids](https://support.google.com/googleplay/android-developer/answer/9888379) downloading `.so` files from outside the store.

What the analysis has to find out:

- the position of the rights holder and license compatibility with GPL-2.0-only;
- the amount of work on the decoder;
- the form: a plugin or part of the distribution, the same process or a separate one;
- the requirements for reception, scanning, recording, OSD and CPU;
- testing: a real HDZero VTX is needed.

## Related projects

All of them descend from `devourer` and `wifi-sdr`. They serve as references: apart from those two libraries, none of their code is in the project.

| Project | What it is useful for |
|---|---|
| [wifi-sdr](https://github.com/snokvist/wifi-sdr), [devourer](https://github.com/OpenIPC/devourer) | The chip driver we use; USB measurements in `FINDINGS.md` |
| [fpvDROID](https://github.com/Auburn/fpvDROID) | Android, weak signal, spectrum, HDZero |
| [Snowcatcher](https://github.com/Astro-Pete/fpv-snowcatcher) | Speck removal, pre-recording, channel map, Windows driver |
| [PlayRX](https://github.com/scerstt/PlayRX) | Several adapters, OBS / RTMP |
| [PitScope](https://github.com/Pwn3dP4nd4/FPV-PitScope) | Qt 6, channel analyzer, HDZero |
| [fpv-display](https://github.com/nkozawa/fpv-display) | macOS, USB 3 stability |
| [kepyur](https://github.com/gilankpam/kepyur) | WebUSB |
