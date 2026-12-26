# Third-party code

`tools/dev.py` downloads the code of the modules at the commits from `tools/pins.json`; it does not get into the repository and is not modified. Everything else in this folder is ours and has the project's license: `codecs/` builds the encoders, `cmake/` and `config/` adapt third-party code to the build.

- **[wifi-sdr](https://github.com/snokvist/wifi-sdr)** · GPL-2.0-only · Windows, Ubuntu, Android

  Turns an RTL8812BU adapter into a radio receiver. Loads the program from `firmware/` into the chip's embedded processor and reads a stream of IQ samples from it over USB, up to 40 MS/s. From this stream the VRX core itself extracts the video, the spectrum and the channel levels. We take only the files from `src/`.

- **[devourer](https://github.com/OpenIPC/devourer)** (inside wifi-sdr) · GPL-2.0-only · Windows, Ubuntu, Android

  A Realtek Wi-Fi driver that runs in the app itself and not in the OS kernel. Starts the chip, sets the frequency and gain; wifi-sdr is built on it. We build only the part for the 8822B, 8822C and 8822E chips, without which wifi-sdr does not build. The code of other chips, some of whose files are under BSD-3-Clause, does not get into the build.

- **[libusb](https://github.com/libusb/libusb)** · LGPL-2.1-or-later · Windows, Ubuntu, Android

  Access to the adapter over USB: through WinUSB on Windows, through usbfs on Ubuntu and Android. devourer and wifi-sdr work through it. We build our own static copy, because we need the RAW_IO mode for Windows, which is available only since version 1.0.30, and libusb in Ubuntu 24.04 is older.

- **[FFmpeg](https://github.com/FFmpeg/FFmpeg)** · LGPL-2.1-or-later, and in the Windows and Ubuntu build, together with x264 and x265, GPL-2.0-or-later · Windows, Ubuntu, Android

  Video recording. On Windows and Ubuntu we build only the H.264 / H.265 encoders (software x264 and x265, hardware NVENC, QSV, AMF on Windows and NVENC, VAAPI on Ubuntu) and MP4 writing from FFmpeg. On Android the system itself encodes through MediaCodec, so only MP4 writing is taken from FFmpeg there. Prebuilt FFmpeg is not suitable because it is under GPL-3.0.

- **[x264](https://code.videolan.org/videolan/x264)** · GPL-2.0-or-later · Windows, Ubuntu

  A software H.264 encoder for recording. Works through FFmpeg when the PC has no hardware encoder.

- **[x265](https://bitbucket.org/multicoreware/x265_git)** · GPL-2.0-or-later · Windows, Ubuntu

  A software H.265 encoder for recording, likewise through FFmpeg and likewise as a fallback for the hardware one.

- **[nv-codec-headers](https://github.com/FFmpeg/nv-codec-headers)** · MIT · Windows, Ubuntu

  The headers through which FFmpeg accesses the hardware encoder of NVIDIA graphics cards (NVENC). There is no NVIDIA code in the package: FFmpeg finds the required library in the graphics driver at run time.

- **[libvpl](https://github.com/intel/libvpl)** · MIT · Windows

  Access to the Intel Quick Sync (QSV) hardware encoder on Windows. The encoder itself is part of the Intel graphics driver; libvpl only finds it and passes it frames from FFmpeg.

- **[libva](https://github.com/intel/libva)** · MIT · Ubuntu

  Headers for VAAPI hardware encoding (Intel, AMD) on Ubuntu. The app loads the libva library itself at run time through `codecs/libva_late.c`. So it also starts without the `libva2` package, only without VAAPI.

- **[zlib](https://github.com/madler/zlib)** · Zlib · Windows, Ubuntu, Android

  Data compression in PNG screenshots.

Outside `third_party` the app uses Qt 6 (under GPL-2.0-only), the Inter font (OFL-1.1) and Lucide icons (ISC). The Windows and Android packages also contain the C++ libraries from LLVM (Apache-2.0 WITH LLVM-exception), the Android package also AndroidX and Kotlin (Apache-2.0), and FFmpeg on Windows is built with the AMF headers (MIT) for the encoder of AMD graphics cards.

devourer loads the Realtek firmware into the adapter. It is unmodified and has [its own license](../installer/licenses/Realtek-firmware.txt), not the GPL.

The full license texts are in the `licenses` folder of the installed app, and on Android in `assets/licenses` inside the APK. The license of the project itself: [LICENSE](../LICENSE).
