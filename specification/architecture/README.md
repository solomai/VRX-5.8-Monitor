# Architecture

How the app that meets the requirements in [prd.md](../prd.md) is built. External facts: [constraints.md](../constraints.md). Implementation details are described by comments in the code; this document has only the decisions, rules and reasons that the code does not show.

## Decisions

| # | Decision | Why | Rejected |
|---|---|---|---|
| 1 | One process: the Qt UI and the core in a dynamic library behind a C ABI | IQ (~320 MB/s) and frames are passed by pointer. The core can be built with a different compiler than the UI, which Windows arm64 needs | The core as a separate process: isolates failures but transfers every frame |
| 2 | Our own demodulator, decoder, gain control, scanning and session. The only third-party libraries are the chip driver (`waybeam-sdr`), libusb and FFmpeg | Speck removal, the channel map and the latency limits need changes inside the decoder | A decoder from another app: we do not control its releases |
| 3 | The hardware boundary runs along IQ banks, not USB | A bank is the same for the adapter, a file and the simulator, and `waybeam-sdr` handles libusb itself | Our own USB transport interface |
| 4 | Session rules know nothing about threads, clocks and hardware: a command, an event and the time go in, an action comes out | Rules C7–C12, D9, D10 and V11 affect each other. This way they are tested without an adapter and without waiting | Rules in threads and callbacks |
| 5 | Queues are limited by the age of the data, not by count | A direct expression of T1 and Q2, independent of the stream rate | A queue of N banks |
| 6 | Video goes to the screen in lines, and the UI thread takes no part | V1. Opening a panel or the map does not delay the picture | Frames through Qt signals |
| 7 | A separate program, `vrx-setup`, changes access to the adapter | The app runs without administrator rights, and the installer and the UI button do the same thing | Scripts for each OS |
| 8 | UI in Qt 6 Quick, version 6.12 | One UI for every OS, direct GPU access through `QQuickRhiItem`, output without vsync, a direct link to C++ | Avalonia, Flutter: their own GPU integration for each OS. Webview: video only as MJPEG |

## Modules

![Modules and dependencies](modules.svg)

| Module | Responsible for | Requirements |
|---|---|---|
| `core/session` | Commands, the rules automaton, timers, stream rate choice, state for the UI, what stops the picture ([metrics](metrics.md)) | C2, C3, C7–C12, A3, D10, V5, V11, U5, U10 |
| `core/source` | IQ banks with a timestamp: adapter with recovery, file, simulator | A1–A3, A5, N3 |
| `core/pipeline` | Threads, queues, gain, signal presence, `VideoFeed` | C5, C6, T1–T5, V1 |
| `core/analog` | Combining receivers, demodulator, speck removal, NTSC and PAL decoder | C4, N1, T3, V9, V10 |
| `core/scan` | Passes, state of the 48 channels, spectrum, choice of the strongest | C1, C7, C8, C13, N2, H1 |
| `core/record` | Encoding, pre-recording, MP4, PNG, disk space | D1–D10 |
| `core/log` | Log, personal data filter, crashes | U6 |
| `core/platform` | Thread priorities, files by path and by `content://` address, what the device gives the app | A3, D6, Q9, U10 |
| `app` | QML, `CoreBridge`, `VideoItem`, settings, sound, keeping the screen on, APK, the macOS app | U1–U4, U6–U10, V2–V8, D6, I7, I8 |
| `tools/setup` | `vrx-setup`: driver or access | A4, I1–I4 |
| `installer` | Packages for Windows and Ubuntu, signing | I1, I2, I5, I6 |
| `tools/cli` | `vrx-cli`: the core without a window, measurements, IQ recording | Q1–Q6 |

- `session` controls the other modules; they do not know about it and are linked to each other only by data types.
- OS-specific code is kept in `core/platform`, `app/platform`, `tools/setup` and `installer`. Outside them there are only short `#ifdef` blocks and one separate file, `core/record/mediacodec.cpp`.
- `core/analog` knows nothing about threads, queues and time: a block of samples goes in, lines come out.
- The UI uses only `vrx/core.h`, and so does `vrx-cli`. So everything the UI can do can be checked without a window.

The rest of the repository: `firmware/` the chip program ([description](../firmware/stream8822b.md)), `third_party/` build rules for third-party code (`dev.py` downloads the code itself), `cmake/` rules for each OS, `tools/pins.json` versions and checksums, `tests/unit` and `tests/env`.

## Threads and queues

![Threads and queues](pipeline.svg)

| Thread | Priority | Input limit | What it loses when it cannot keep up |
|---|---|---|---|
| `usb` | highest | `waybeam-sdr` transfers: 256, on a phone 768 | nothing: only copies the bank and never waits |
| `demod` | high | 20 ms | the oldest banks |
| `decode` | high, sleeps while `demod` keeps up | 26 ms | the oldest blocks |
| `scan` | high, only during a scan | 1 step | a step it did not take in time |
| `render` (Qt) | high while there is video | no queue | intermediate updates: draws the latest state |
| `gui` (Qt) | normal | no queue | same |
| `control` | normal | commands | nothing |
| `encode` | below normal | 4 frames | the oldest frame, which will be missing from the recording |
| `writer` | below normal | a packet ring, from 5 s | the oldest seconds if the disk hangs for long |
| `log` | normal | 1024 lines | the newest lines, and it writes how many |

- **Age is counted from the capture of the bank,** not from its arrival: after a host pause banks arrive together, and only this way can the old ones be told apart. So 20 and 26 ms do not add up, and Q2 (30 ms) is met. The clock is monotonic; changes to the OS clock do not affect it.
- **`demod` decodes by itself** while demodulation and decoding together take less than 0.6 of a bank's time and fewer than four banks wait. This saves a wake-up for every bank and keeps the data in the cache of one core: a fifth less CPU time, and the lines are ready sooner. Otherwise the block goes to `decode`, and the two work at the same time.
- **A constant lack of CPU** lowers the limits to 4 and 8 ms and turns the “Weak signal” mode off for 60 s: a picture with specks is better than a picture with holes.
- **A gap** travels on as the number of lost samples, so the decoder knows where in the frame it is (T3).
- **Two loss counters** (T4): gaps in `BankMeta::seq` belong to USB, data dropped from queues belongs to the CPU.
- **Order of concessions:** recording, display, decoder. USB reception never waits.
- **Calls that take seconds** (opening the adapter, USB 2 → 3) are made by `source` in its own thread; `control` does not wait for them.

### Thread priorities

| OS | Method |
|---|---|
| Windows | `SetThreadPriority`: `usb` TIME_CRITICAL, processing and `render` HIGHEST, recording BELOW_NORMAL |
| Ubuntu | nice −15 for `usb`, −10 for processing and `render`, 5 for recording. The RealtimeKit service grants negative nice over D-Bus, without administrator rights; without it the priority is normal. `setcap` is not suitable: the program loses access to the desktop portals |
| Android | nice −10 for `usb`, processing and `render`, 5 for recording. If `usb` is above processing, the phone loses more banks |
| macOS | QoS classes: `usb` USER_INTERACTIVE, processing and `render` USER_INITIATED, recording UTILITY. By them the system also chooses between fast and economical cores |

## Decoder

![From the signal to the screen](picture.svg)

The signal is computed in float at 20 MS/s, the lines from “Grid” on at 13.5 MHz. `core/analog/simd.h` holds what the compiler does not vectorize well by itself: 8 numbers at once on x64, 4 on arm64.

| Stage | How it works |
|---|---|
| Leak | Each receiver adds a constant of its own, a leak of its oscillator: it was only 16–21 dB below the carrier in one of them, at any gain. Beating with the carrier it covers the picture with a fine pattern and costs range. The carrier goes around a circle, and the leak is the center of that circle: this is right even for a transmitter in the middle of the band, where a mean would take the signal itself for the leak |
| Channel | Frequency shift, ±9 MHz filter, 40 → 20 MS/s. The center of the video is brought to the center of the filter: cheap VTXs are off by 1–2 MHz |
| Two receivers | They run sample for sample, no alignment is needed. The weights are the principal eigenvector of the power matrix. It is measured behind the channel filter on the last 64 of every 512 samples, so a transmitter beside does not matter; the receivers are added before the filter, which then runs once instead of twice |
| Filter of the receiver | The chip has a high-pass filter of 26–43 kHz, another one at every gain. When the carrier crosses the middle of the band (sync pulses, black outlines of the OSD, gray on R2 and R7), the filter charges up, and for 5 µs the charge beats with the carrier: waves to the right of every sharp edge. The charge is added back; its size is learned from the signal in 5–20 ms, because with the right one the amplitude of an FM carrier is steady |
| Demodulator | Phase difference of neighboring samples. Below 12 dB, if “Weak signal” is on, the Viterbi algorithm tracks the carrier frequency, followed by a narrow band. Back from 13 dB, and below −7 dB: that is noise alone, which the narrow band would show as a picture |
| Specks | Only in the normal mode: Viterbi makes almost no extra turns |
| Sync | The search sums lines with the NTSC and PAL periods: 48 lines, and every fourth time 200 for a weak signal. Then a Kalman filter tracks the phase and the period, which stays within 2 % of the standard. The decoder notices a standard change by itself; the new picture takes up to 100 ms |
| Field | Its start is found by the broad pulses of vertical sync; where they are not heard, up to 50 fields are counted without them. An even number of half-lines in several fields in a row means a progressive camera: it gives every second line of the frame, the others are drawn or repeated |
| Grid | The line is resampled to 13.5 MHz (BT.601) from the measured sync pulse |
| Color | A Kalman filter tracks the subcarrier phase from the bursts, so color holds even after missing lines. One color sample per two pixels: its band is 1.1 MHz |
| Luma and color | From a line to the next one of the field, in PAL to the second next, the subcarrier changes its sign and luma does not. So half the difference with these neighbors is color and the rest is luma; the more similar neighbor counts more. This takes one line of latency, two in PAL. Without “Clean text and color” everything near the subcarrier counts as color, and letters get colored fringes. In PAL the color of adjacent lines is also averaged, which removes a phase error |
| Picture | In this order: noise reduction, lost lines, in-between lines, levels, RGBX. The frame is kept in 16-bit numbers of 1/64 IRE |
| Noise reduction | Only together with “Clean text and color”. Similar neighbors in the line and the line above are averaged. Where nothing has changed since the previous frame, it counts as much as all of them together: this takes another third of the noise away. The change is averaged with its sign over nine points, so even faint motion leaves no trace |
| In-between lines | What is still comes from the previous field at full sharpness, what moves is drawn between the lines above and below along the most similar direction. The change since the previous frame keeps its sign while five neighboring points are added up: noise cancels out, motion does not, so on a noisy signal motion is still seen. Sharp edges tremble from frame to frame, so a shift by 0.4 of a pixel does not count as motion. A drawn point stays within 5 IRE of the lines above and below: a wrong direction leaves no dots |
| Lost lines | Drawn in the same way as soon as the next good line comes: up to 24 in a row, the one in the middle first. The lines that did come do not wait for this |
| Levels | Black and white come from the histogram of a field after noise reduction and move by a twentieth of the way per field, so the brightness does not jump. Their limits give a dim camera more contrast but do not turn a dark scene into a bright one |

- **The sign of a speck** is the distance of the signal from zero, not a brightness jump: OSD letters give jumps too. A spot of up to 12 samples is restored from its neighbors with a model of brightness and subcarrier, so color does not suffer.
- **SNR:** the carrier level is taken from 12.8 µs parts separately, while noise is averaged over ~4 ms. Otherwise fading on a moving drone would look like noise.
- **A fade, a hole of a few µs, a burst of Wi-Fi:** the amplitude of an FM carrier is steady, so where it is not, the carrier is broken. This is checked every 3.2 µs, on a weak signal only the level every 12.8 µs. A broken line counts as lost. Sync coasts over it: noise knows nothing about the phase and the levels, and learning from it moved the brightness of the next hundred lines.
- **No more than a third of the lines** is hidden on average, so at the edge of reception the picture does not freeze unnoticed but shows noise.
- **The transmitter is gone:** the decoder outputs at most two lines in a row without a sync pulse, so the last frame stays on the screen instead of “snow”.

## IQ source

The `BankSource` interface has three implementations: `AdapterSource`, `FileSource` (recordings made by `vrx-cli adapter --record`) and `SimSource` (only with `VRX_DEV`). `AdapterSource` reaches the hardware through the narrow `Radio` interface, which tests replace with a fake.

- **Finding the adapter** (A1). `core/source/adapters.txt` gives the candidates; the build also makes the INF, the udev rule and the Android filter from it. After opening, a register with the ID confirms the chip. The other way round is impossible: without WinUSB, Windows does not let the chip be queried. A new adapter is a line in the list, provided `waybeam-sdr` knows its ID too. The USB list is read twice a second; no OS events are needed.
- **Several adapters** (A5). The RTL8812BU/8822B has no serial number, so an adapter is recognized by its connector. In USB 2 and USB 3 modes the same connector has different port numbers, and the ID holds both. If the chosen adapter is absent, whichever is present works; when the chosen one returns, the picture does not jump to it by itself.
- **USB 2 → 3** (A2). The adapter disappears from the bus and appears again. In the “Opening” state this is not a disconnection: `source` waits up to 14 s. First comes a normal request, then a forced one, and on Linux and Android also a port reset. There are no further attempts, otherwise on a port without USB 3 the adapter would switch forever. On macOS the system may never answer the command that disconnects the chip, so the request runs in its own thread, and after 2.5 s `source` goes on without it.
- **Failure reason:** no adapter, no driver or no rights, busy, USB 2 only, does not start (three failed starts in a row). As soon as the cause is gone, reception starts by itself. For the first 2 s after connection no errors are shown: the OS is still setting the device up.
- **Recovery** goes from cheap to expensive: a pulse in the chip (0.4 ms) → stream restart (~250 ms) → reopening (~2.3 s) → waiting for the device. If there are no banks for 150 ms, the state becomes “Restarting”. While scanning it takes 3 s, because every retune stops the stream; shorter pauses are summed up in the log every 10 s, a single one only if it took more than 1 s.
- **Gain** (C5, C6). `demod` measures the level, a rule in `core/pipeline` chooses the gain, and the stream is not restarted. Each bank carries its own gain, so a change does not cause another one until it takes effect. The target is −12 dBFS, and within −18…−6 the gain stays put; a louder signal is turned down in 1 ms, a quieter one is turned up after 50 ms, so Wi-Fi bursts do not make it swing.
- **Auto rate** (N3): 40 → 20 MS/s when 3 of 5 seconds have over 2 % losses, when there were 3 restarts in 10 s, or when the CPU constantly cannot keep up. It does not go back by itself, because the picture would blink. What returns it to 40: a choice in the settings, a good or fair port check, another port, reconnection, a new launch.
- **Android** hands over the device only through `UsbManager`: `app` passes three functions to the core (`vrx_usb_host`), and the core gets a descriptor. The system asks for the permission, and asks again after USB 2 → 3 unless “Always” is chosen: to it, this is a new device. Android does not name the connector, so the adapter's place is the bus and the order on it. In the background reception stops.

Changes in the behavior of `waybeam-sdr` and devourer that the build makes, because we do not edit their code:

- **RAW_IO on Windows** is turned on by a substituted function (`third_party/config/windows/raw_io.cpp`). The substitution must cover the whole library: if even one file is built without it, the linker may take its copy, and the mode silently stays off. Then a bank takes 225 µs instead of 162, and at 40 MS/s only 205 are available.
- **Short pauses on Windows** (`exact_sleep.h`): devourer asks for 1 µs, the system gives 15.6 ms, and opening the adapter would take over 40 s instead of 1.5.
- **The logs** of both libraries are redirected to ours (`driver_log.h`, `android_log.h`).

## Session

![Session states](session.svg)

`control` is the only thread that changes the state, so the rules have no locks. It passes an event to the rules (`Rules`) and performs the actions they return. The rules also name the event (`Rules::why()`), and the log shows it as the reason: `mode: viewing R8 -> map, map opened`.

| Event | Reception | Auto search | Recording |
|---|---|---|---|
| Launch, there is a saved channel | Viewing on it | Off | – |
| First launch, no channel | Scanning without pauses until a find. If stopped: R1, “No signal” | Stays off | – |
| Auto search turned on | Scanning at once, or after the recording stops if one is in progress. The current channel is remembered | On; paused while recording | Goes on |
| Auto search turned off | The last active channel. If no transmitter was found, the channel from before it was turned on | Off | – |
| Map opened | Scanning without pauses | Pause | Stops, file saved |
| Map closed without a choice | The previous channel. If there was none yet, the first search goes on | Countdown restarts; if there is no picture, scanning at once | – |
| A pass found nothing, but there was a picture before it | The same channel: the decoder sees a weaker signal than scanning can hear | Countdown restarts | – |
| Several transmitters, and the receiver is overloaded | One more pass, quieter, at most one: otherwise the levels are compared inaccurately | – | – |
| Channel chosen | Viewing on it | Off | Stops if the channel is different |
| “Record” pressed during auto search | Viewing, the pass is canceled | Pause | In progress |
| “Record” pressed without a signal, there is video in the buffer | No change | Pause | The file starts from the buffer, 60 s are counted from the press |
| PAL / NTSC standard changed | No change | – | Stops, file saved |
| Out of space, or the folder or encoder does not work | No change | Countdown restarts | Stops, what was written is saved |
| Signal lost | “No signal”, frame dimmed | No countdown | Goes on, gets no new frames |
| No signal for 2 s | Auto search is on and nothing is being recorded: scanning | No countdown | Goes on |
| No signal for 60 s | – | Scans after the recording stops | Stops, file saved |
| Adapter disconnected | “Unavailable”, the same channel after it returns | Kept | As on signal loss |
| App in the background (Android) | Off; on return the same channel or the open map | Kept; on return scanning at once | Stops, file saved |
| USB port check in progress | No change | Countdown stands still | No change |

- **The signal is lost** when the decoder's `sync_snr` is below 2 for 250 ms or there have been no new frames for as long. A short fade is over within that time.
- **Without a signal no frames go to the recording or to pre-recording.** Otherwise a frozen frame would push the very moment of the drone's crash out of the buffer (D9).
- **Weak reception** (V11): the average SNR over 0.5 s is below 9 dB twice in a row; it ends from 10 dB and is armed after 2 s from 12 dB. OSD becomes unreadable at 3 dB: a margin of 6 dB, that is twice the distance. A new warning number appears only after good reception; `app` uses it to count the 10 beeps.
- **Persistent losses** (V4, T5): over 1 % per second in 3 of the last 5 seconds, ending after 5 good ones. The numbers are a rough guess.
- **USB check** (U5) counts losses for 20 s on top of viewing at 40 MS/s. A good port: up to 0.1 % losses without restarts; a fair one: up to 2 % and at most one restart.
- **Sound and keeping the screen on** come from the OS (`app/platform/system.cpp`). Qt Multimedia is not suitable: on Ubuntu an app with it does not start without `libva`.

## Scanning

- **A pass:** 31 steps of 20 MHz from 5350 to 5950 MHz, the same for the map and auto search, always at 40 MS/s. A step sees ±20 MHz but answers for the middle ±10: at the edge the chip's filter no longer holds back aliasing.
- **A step** takes 14 ms of recording (200 lines confirm a weak signal) and ~20 ms of retuning. Cell states and the spectrum are updated after every step.
- **The Wi-Fi pass.** In 14 ms a beacon is heard in one pass out of seven. So with the map open, after the first pass and then after every 13, the scanner listens to 10 pairs of Wi-Fi channels for 113 ms each. Auto search does not need the networks.
- **Each step has its own gain.** The first pass runs at 30 dB. If a transmitter overloads the receiver, only the steps within 60 MHz of it get quieter, otherwise a nearby VTX would hide the rest of the band. The measured loss of sensitivity is added to the levels so that they can be compared.
- **A sweep has a number** that every bank carries: banks of the previous sweep are dropped. Choosing a channel cancels the pass at once.

| Signal | Sign |
|---|---|
| Analog video | A hump of power in which the decoder's `LineSearch` found the line period. The frequency is the center of power |
| Wi-Fi | A burst with an edge: present on one side of the channel boundary, absent on the other. Bursts alone are not enough: a strong transmitter outside the band gives them too. A channel that is 8 dB weaker than its neighbor and slopes away from it is a trace of a strong network. The width is 20, 40, 80 or 160 MHz at a multiple of itself, so networks side by side do not merge; 60 MHz is one of 80 with a part not heard yet |
| Digital video | A flat steady block from 14 MHz without lines, both edges visible. HDZero and DJI are not told apart |
| Trace of a strong transmitter | Dropped: 15 dB weaker at 40 MHz from it, or 30 dB weaker closer than 45 MHz |

- **A shared list of signals** feeds both the map and the spectrum. The channel nearest to the transmitter gets “video”, the others within 9 MHz get “adjacent”.
- **Aging:** video disappears when its frequency has been passed twice in a row without it; a lost step does not count as empty. When idle, a Wi-Fi network is on air less than 1 % of the time and only in one 20 MHz channel, so every 20 MHz age separately: after 45 s of silence they are dimmed, after 3 min they leave the network.

## Video to the screen

- **`VideoFeed`** holds one frame, and each line has the number of its write. `decode` overwrites lines; `render` copies those it has not seen yet and discards a line that changed meanwhile. When a field ends, the new lines are at both ends of the frame, and only these two bands go to the graphics card. There are no locks and no queues, so nothing can fall behind.
- **Whole fields** (V12): the lines wait in `decode` for the end of their field and are written at once. If `render` meets such a write halfway, it shows nothing new: the core calls it again in less than a millisecond.
- **`VideoItem`** is a `QQuickRhiItem` with a permanent texture of the signal size (720×576 or 720×484). The shader draws in this size too, and Qt scales the result to the window.
- **Drawing without the UI thread.** The core says “there is something new” at most once every 2 ms, `scheduleRenderJob` wakes `render`, and it draws without synchronizing with `gui`. Where Qt has no separate `render` thread, the update goes through `gui`.
- **No waiting for vsync** (`swapInterval 0`).
- **Direct3D 12 on Windows,** where the graphics card has it: 460 drawings per second take a third less CPU time than through 11, Qt's default. The start is 0.4 s longer. `QSG_RHI_BACKEND=d3d11` brings 11 back.
- **Correction** (V8) is one 3×4 matrix computed by the core. The shader, `encode` and PNG all apply it, so what is saved matches the screen.
- **Shaders** for OpenGL ES are built as `300 es`: the `100 es` version, Qt's default, has no `gl_VertexID`, and the video on a phone would be black.
- **Latency** (Q1) is computed for every line: from the capture of its bank to the moment Qt handed the frame to the screen. The monitor's own time is not included.

## Recording

- **The frame time** in the file is the capture time without scanning pauses: lost frames do not speed up the video, and signal loss stays as a pause. Pre-recording has no pauses.
- **Proportions.** The pixels of 720×576 and 720×484 are not square: MP4 keeps its own resolution with the format in the header, PNG is stretched in width.
- **The encoder** is chosen by trial: the first hardware one that encoded 5 test frames, otherwise x264. The order: NVENC, QSV, AMF on Windows; NVENC, VAAPI on Ubuntu; VideoToolbox on macOS; only `MediaCodec` on Android. An encoder that fails mid-recording is replaced by a software one in a new file; where there is none, recording stops after three failures.
- **There are no B-frames,** every encoder returns a packet at once. Otherwise the last frames would stay inside it after signal loss.
- **The ring of encoded packets** is shared by recording and pre-recording. 15 s at 8 Mb/s take ~15 MB; uncompressed frames would take ~500.
- **A key frame every second,** and every second is an MP4 fragment: a crash costs the last fragment (D4). After the stop FFmpeg writes the index, and the file becomes a regular MP4. A new file (D8) starts with a key frame without losses.
- **Files** are named by the core: `VRX_2026-12-25_17-05-33_R8.mp4`, `.png` for a screenshot. An existing file is not replaced; the name gets `_2`.
- **Disk space** is checked every second: a warning below 30 min, a stop below 50 MB.
- **The codecs** are built statically by `third_party/codecs`; from FFmpeg only the encoders and MP4 are taken. NVENC, QSV, AMF and VAAPI are taken from the driver at run time; the app starts without them too.

### Folders

| OS | Default | Another folder |
|---|---|---|
| Windows, Ubuntu, macOS | `VRX` in the user's Videos (`Movies` on macOS) and Pictures | Any writable one |
| Android 11+ | Shared `Movies/VRX` and `Pictures/VRX` | Through the system window: device storage, SD card, USB. The system does not give out the storage root, `Download` or `Android`; nested folders such as `Download/VRX` are fine |
| Android 9–10 | The app's folder: the shared one needs a separate permission | Through the system window; not tested on a device |

For a chosen folder Android gives a `content://` address instead of a path. `Folders.java` creates the file, the core writes through a descriptor (`vrx_folder_host`), and Java closes it again: only then does the file appear in the gallery. In the default folders the core writes by path, which the gallery does not notice, so `Files.add` tells it about every finished file. A descriptor without random access, which cloud storage may give, is not suitable: MP4 is completed at the beginning of the file. Where the system has no picker window, the rows in the settings are inactive (`Host.folders`).

## ABI boundary

Full description: [`core/include/vrx/core.h`](../../core/include/vrx/core.h).

- **State and events are separate.** State can be skipped and read later, an event cannot.
- **Codes, not texts.** `app` adds the words for the user from a dictionary.
- **The first field of every structure holds its size,** so new fields do not break a program built with an old header.
- **The core runs the channel, scanning, auto search and recording;** `app` only passes on the user's commands.
- **`app` stores the settings and the last channel** (`settings.ini`); the core receives them as a command and says which channel to save.
- **`app` checks for AVX2** before the first call to the core, otherwise the app would crash without an explanation.

## Installation and access

| | Windows | Ubuntu |
|---|---|---|
| Package | `vrx-5.8-monitor-windows-x64.exe`, NSIS | `vrx-5.8-monitor-ubuntu-x64.deb` in `/usr/lib/vrx`, with Qt and FFmpeg inside, and a udev rule |
| `vrx-setup check` | Whether the adapter works through WinUSB, and if there is no adapter, whether our driver package is present | Whether the adapter is free of the Wi-Fi module and there are rights to the device |
| `vrx-setup install` | The WinUSB driver package, without `.sys` files of our own | `/etc/modprobe.d/vrx.conf`: the Wi-Fi modules do not take the USB IDs on the list, the adapter is released at once |
| Where consent is asked | Installer page or the “Install” button | The “Allow” button on first launch |
| Who grants rights | The installer or UAC | `pkexec` by the `org.vrx.setup.policy` rule |
| `vrx-setup remove` | Removes the driver package and the certificate | Lifts the ban; also called when the `.deb` is removed |

- **Android:** `vrx-5.8-monitor-android-arm64.apk`, without root and without `vrx-setup`: the system permission gives access.
- **macOS:** `vrx-5.8-monitor-macos-arm64.dmg` with the app, for Apple silicon and macOS 14.4+, the minimum of Qt. The system has no driver for the adapter, so neither permissions nor `vrx-setup` are needed. The signature is ad-hoc, without an Apple account: the first launch of a downloaded app has to be allowed in the system settings (“Open Anyway”).
- **The name** “VRX 5.8 Monitor” is used wherever the system shows it. The technical names are short, `vrx` and `VRX`: updating over a previous version and the saved settings depend on them.
- **Consent** (I3) is always required. The change affects all RTL8812BU/8822B adapters in this PC, and the request says so. If the network runs through the adapter, a warning is added.
- **A shared module on Ubuntu.** The ban is an `alias` for our USB IDs only, because `blacklist` would turn off other adapters too. If the module serves another adapter, it takes ours as well after every connection, and the udev rule takes it back at once with `vrx-setup release`.
- **Another WinUSB driver,** for example from Snowcatcher, is suitable; we do not ask to replace it.
- **The driver package** is kept ready-made in `installer/windows/driver`. `dev.py driver windows` makes it only when the adapter list has changed, so an app update does not touch the driver. The build checks the INF against the catalog and the list.
- **Signing.** Without a signed catalog Windows x64 will not install the package. For now the certificate is our own: `install` adds it to the trusted roots, `remove` takes it out, and the key is deleted right after signing. A purchased one (I6) is enabled by the `VRX_SIGN` variable with a command that signs a file in place.
- **Silent installation** on Windows: `/S` without the driver, `/S /DRIVER` with it.
- **Leftovers are removed from the packages** by `app/trim.cmake`, `app/platform/macos/trim.cmake` and `app/platform/android/build.gradle`: Qt styles except `Basic`, unused plugins, debug symbols. Programs with symbols stay in `.build/`.
- **ICU on Ubuntu has no data** (`app/platform/linux/icu_data.c` instead of 32 MB), so Qt there cannot sort by language rules, convert old text encodings or name time zones. The app does none of this; numbers and dates come from Qt's own tables.
- **The APK of a release** is packed with Zopfli: 5 % smaller, a few minutes longer.
- **Licenses** are added to the package by `tools/notices.py`.

## Log

One per process, in English, 2 files of 5 MB. Every line goes through a filter that removes MAC addresses, serial numbers, the user name and the home folder (U6). How it works inside, with a diagram: [log.md](log.md).

- **Whoever writes never waits.** `log::add()` copies the format's address and the arguments into a queue without a lock. The `log` thread makes the text, filters it and writes the file. The compiler checks the arguments against the format.
- **Urgent threads** (`usb`, `demod`, `decode`, `scan`, `render`) do not even wake `log`, since a wake-up costs more than the line itself: while a source is open, `control` does it every 50 ms. If `control` is stuck, `log` wakes by the clock after 150 ms; after that, or if no source is open, they wake it themselves. The driver's `fprintf` goes the same way (`third_party/config/driver_log.h`), because it reports lost banks from `usb`.
- **Before the process may end,** the log is given time to finish: `vrx_log_flush` at the exit, after a fatal Qt error and when Android moves the app to the background. If the system kills the app, only lines not yet written are lost, usually those of the last fraction of a millisecond, for urgent threads of the last 50 ms, or 150 ms if `control` is stuck.
- **Where to look for a cause:** the table below, then `adapter:`, `signal:`, `scan:` (transmitters appearing and disappearing), `record:`, `encoder:`, `ffmpeg:`, `setup:`, `qt:`; metrics once a minute of viewing. **If the picture stuttered,** look for `problem:`: [Metrics](metrics.md#reading-a-log) explains it and the lines `perf:`, `reception:`, `filters:`, `device:`.

| Line | What it tells | When |
|---|---|---|
| `user got message "No signal on R8"` | Every message the user saw: short ones, warnings, the title in the middle of the window, the search for a transmitter, weak reception, the result of the USB check | When it appears. That it went away is not written |
| `mode: viewing R8 -> map, map opened` | Viewing and where, `searching`, `map`, `closed`; `(auto search)` if it is on; the reason | At every change, before its consequences. Not for a scan of auto search that changes nothing: `perf:` counts those |
| `pipeline: sparkles on -> off` | What the received data goes through: receivers, filters, enhancements, format, colour, rate, gain. With a reason, if the app did it itself: `pipeline: rate 40 -> 20 MS/s, USB losses`, `pipeline: weak signal paused, …` | All of them before the source opens, then a switch at once, a slider after a second of silence |
| `settings: search every 30 s -> 15 s` | The other settings of the core: recording, auto search, the chosen adapter | The same |
| `app: …`, `window: …` | What the core does not know: language, indicators, sound, whether the folders are the usual ones; the map, the settings, full screen | At the start and at every change |
| `problem: …` | The picture stood or data is lost all the time, and because of what | At once |
| `perf: …`, `reception: …`, `filters: …` | Load, losses, latency, stutters; the signal; what the filters do and cost | Once a minute of viewing, and sooner after a change |
| `state: …` | The mode and all settings in one line | Next to the metrics, half an hour after the start and then every 30 minutes, in every new file, at the start of a recording, at the top of a saved log |

- **A crash:** the `crash:` line, after everything that was in the queue. The crashed thread gives `log` 0.2 s for this. If `log` does not answer, the thread writes only the reason itself, without details. If the process simply vanished, the next launch writes `the previous run did not finish`; on Android after `app: in the background` this is normal.
- **The chip driver:** lost banks are summed up once a minute; details wait in memory and get into the log only when the adapter did not open or did not get to USB 3, the stream stopped or the program crashed. All lines at once: `VRX_DRIVER_LOG=1`, stderr.
- **`usb: other devices: …`** (Android): what is connected besides the adapter. A USB 3 flash drive there shows whether the converter passes USB 3.
- **`log: N lines lost`:** the queue was full, that is, more than 1024 lines came faster than the disk took them; or the file did not take them, for example because there was no space.
- **`log: slow disk`:** writing the log took more than 200 ms, usually it is a few µs. How many times, how long and when; at once the first time, then once a minute. Recording goes to a disk too, so compare the time with its troubles.

## Build

Every package can be built on both Windows x64 and Ubuntu 24.04 x64: `build-{windows, ubuntu, android}` with the `.cmd` extension on Windows or `.sh` on Ubuntu. Only macOS needs a Mac with Apple silicon: `build-macos.sh`. The script does everything, starting with downloading the tools, and puts one file into `build/<system>/`.

- **All the logic is in `tools/dev.py`:** `package`, `setup`, `build`, `test`, `driver`.
- **Intermediate files** are in `.build/`, tools in `.tools/`. Both folders can be deleted, except `.tools/test.keystore`: an APK with a different key does not install over the previous one.
- **The development version** (`dev.py build`, `dev.py test`) has its own folder `.build/<system>-dev/` and `VRX_DEV`: the simulator, unit tests, substitute states. The packages do not have these. The exception is `package android-emulator`, which is not given to users.
- **Tool versions** are pinned in `tools/pins.json`, the same on every system. What Gradle downloads is checked against `app/platform/android/gradle/verification-metadata.xml`, and an unknown or changed library stops the build. After a version change in `build.gradle`, `gradlew --write-verification-metadata sha256 assembleRelease` in `.build/android/app/android-build` adds the new checksums; `aapt2` has its own file for each system.
- **Libraries in the Windows package** are collected by `app/platform/windows/libraries.cmake`, because Qt for Linux has no `windeployqt`. A new Qt plugin has to be added to its list.
- **Ubuntu from Windows** is built in WSL. Intermediate files and tools then live in `~/.cache/vrx`: a Windows disk has no Linux file permissions.
- **Only on Windows:** the unit tests for Windows and `dev.py driver windows`.

## Release

Packages for users are built by GitHub Actions (`.github/workflows/release.yml`) with the same `dev.py` commands, from scratch every time.

| How to start | Version | When |
|---|---|---|
| Actions → Release → Run workflow → `patch`, `minor` or `major` | The next one after the latest tag; the release itself creates the tag | A regular release |
| `git tag v1.2.3`, then `git push origin v1.2.3` | From the tag | A specific number is needed |
| Run workflow → `build-only` | The last released one | To check the build: the packages stay in that run for 3 days, there is no release |

1. **`version`** determines the number and stops the release if the tag is wrong.
2. **`build`** builds the packages at the same time. For Windows, Ubuntu and macOS the unit tests run first. Re-run failed jobs repeats a failed part.
3. **`sign`** replaces the test signature of the APK with the release one and checks the certificate.
4. **`publish`** attests the packages and creates the tag and the release only when all of them are ready, then deletes the releases with lower numbers. Their tags stay, and with them the source code of every version.

- **The version** exists only as a git tag `vX.Y.Z`, each number up to 999. `dev.py` takes it from the `VRX_VERSION` variable, on a developer's PC from the latest tag, and while there are no tags, from `CMakeLists.txt`.
- **The commit** follows the number in every build that is not a release, for example `0.1.0 (fcae7c9)` or `0.1.0 (fcae7c9, modified)`: such a build repeats the number of the last release. It is shown in the app, `vrx --version` and `vrx-cli`; package and exe properties hold only the number. The log names the commit in a release too: every start begins, under a line of dashes, with `VRX 0.1.0 (fcae7c9), built 2026-12-31 17:17, Qt 6.12.1`, in `vrx-cli` only up to the comma. A release is a build with `VRX_RELEASE=true` or from an unchanged checkout of the tag.
- **File names have no version,** so links to the latest packages are permanent: `https://github.com/solomai/VRX-5.8-Monitor/releases/latest/download/<file>`.
- **Authenticity.** `gh attestation verify <file> --repo solomai/VRX-5.8-Monitor` confirms that this workflow built the file; the commit is on the [attestations page](https://github.com/solomai/VRX-5.8-Monitor/attestations). This does not vouch for the third-party code inside.
- **Releases are immutable** (Settings → General → Releases): the files and the tag of a published one do not change. The number of a deleted one cannot be used again, so a mistake is fixed by the next version.
- **The APK release key** is in the secrets `ANDROID_KEYSTORE` (base64) and `ANDROID_KEYSTORE_PASSWORD` of the environment `release`, open only to `main` and the tags `v*`. Only `sign` sees it, and that job runs no third-party code. Without the key a release stops, and `build-only` leaves the test signature. GitHub does not give the key back, and an update signed with another one does not install, so a copy outside GitHub is needed.
- **GitHub may have no free Mac.** After 15 minutes it cancels the `macos` build, and nothing is published. Re-run failed jobs repeats only that build.
- **The macOS package** is also built by `tests.yml` on every push: it is opened there on macOS 26 and stays in the artifacts of the run for 14 days.
- **Third-party actions** are pinned to commits; there is no cache between runs.
- **A 403 refusal in `publish`** is possible if the commit changes `release.yml` itself and a newer one was pushed to the branch during the build. Start the release again.

## Testing

**Unit tests** (`tests/unit`, `dev.py test`) need no hardware. They run on the developer's PC, on every push (`.github/workflows/tests.yml`, unless only documents have changed) and before a release.

| Test | What it checks |
|---|---|
| `rules_test` | The [session](#session) event table |
| `journal_test` | The cause of a stutter: on made up numbers and on the live pipeline with one stage slowed down on purpose; what the log and the user get (U10) |
| `queue_test`, `feed_test` | Age, order and gaps in the queues; passing lines to the screen (T1–T3, Q2) |
| `adapter_source_test` | A fake `Radio`: connection, USB 2 → 3, rights, hangs, sleep, losses, two adapters (A1–A3, A5, C5, N3, U5) |
| `adapter_test` | The `waybeam-sdr` build with our substitutions, the adapter list, Android access |
| `signal_test` | Before the picture: the error of the demodulated frequency, two receivers, line search, no memory allocated during reception |
| `analog_test`, `decode_test` | Colors, standard, frequency offset, losses, noise, fading |
| `picture_test` | Picture quality: what every filter and setting leaves of its own defect (V9, V10), weak signal, lines in place, how soon the picture comes |
| `pipeline_test` | Between the threads: capture time, dropping old data, the last lines, the frame for recording, counting (Q1, Q2) |
| `scan_test` | One VTX is one channel, Wi-Fi is not video, aging |
| `record_test` | Pre-recording, pauses, splitting, a slow disk, a crash, proportions, `content://` folders |
| `log_test`, `driver_log_test` | The log without personal data, nobody waits for it, the last lines and the reason of a crash; the driver's lines |
| `setup_test`, `core_test` | `vrx-setup` for Ubuntu on a substitute file system; the ABI |

- **Quality** is an error from the known truth of a generated scene, with an upper limit only: a better result never fails. A known defect is printed without a limit, so that the test does not call it normal.
- **`tests/mutants.py`** breaks the core in a hundred places, which the tests must notice, and makes a dozen changes for the better or just as good, which they must accept. Run it after changing the decoder, the queues, the recording colors or their tests.
- **`tests/speed.py`** compares how much CPU each stage takes now and in `main`. By hand only: a time limit in a test would fail at random.
- **`tests/sanitize.py`** runs the tests with the compiler's checks of memory and data races. By hand, on Ubuntu or in WSL.
- **`tests/env/macos/check.py`** opens the window with the simulator on GitHub's Mac, then installs and opens the package. It looks for errors and leaves screenshots.

**Environment checks** (`tests/env`, `.cmd` or `.sh`) tell whether the PC and the adapter are ready, and change nothing.

| Check | What it shows | What it needs |
|---|---|---|
| `build-tools` | Whether the PC is ready for building | – |
| `computer` | Whether the CPU, encoder and graphics card keep up (Q1, Q2, Q6) | The development version |
| `adapter` | Access, USB 3 port, losses at 40 MS/s | VRX and the adapter |
| `picture` | Channel, level, latency and losses of the live picture | The same and a powered transmitter |

## Still to confirm

| Assumption | How to check | If not confirmed |
|---|---|---|
| A phone with USB 3 receives and keeps up with processing 40 MS/s, also in the “Weak signal” mode. This also gives the Q6 target for Android | A phone, the adapter, a VTX, a USB-C converter with USB 3 lines | Auto goes to 20 MS/s; then fast cores only, splitting `demod` into two threads |
| The driver stays after switching USB 2 → 3 and after a restart | A PC with the VRX package: unplug the adapter for 10 s, then restart the PC | `UpdateDriverForPlugAndPlayDevices` for each port or a higher `FeatureScore` |
| Reception recovers after PC sleep (A3) | Laptop sleep during reception | Changes in `AdapterSource` |
| The first hang fits into Q4: up to 200 ms to detect and ~250 ms to restart. This is a calculation | A port on which the stream hangs | Change Q4 or the detection time in `waybeam-sdr` |
| The chip program from `firmware/` is no worse than the newer one from `waybeam-sdr`, which starts sending a bank ~3 µs earlier | The losses of both on the same port | Take the newer one |
| The decoder shows a real NTSC camera no worse than a synthetic signal. Confirmed for PAL | A VTX with an NTSC camera | Improve `core/analog` using an IQ recording |
| The 9 dB threshold warns in time as the drone moves away. Confirmed on recordings with added noise | A VTX behind 2–3 walls | Another V11 threshold |
| The 6 dB threshold keeps two VTXs from replacing each other on every pass | Two identical VTXs | Another C8 threshold |
| There are no false signals when the VTX is right next to the adapter | The map with a powered VTX beside the adapter | One gain for the whole pass |
| A flat block without lines really is digital video. Checked only with a synthetic signal | HDZero or DJI on air | Remove the mark: H1 is not mandatory |
| A chosen folder works on a real phone. Confirmed on an emulator with Android 15 | A phone with an SD card or a USB drive, also Android 9–10 | Fixes in `Folders.java` or a limitation in `readme.md` |
| Recording through AMF and VAAPI | A PC with an AMD graphics card, a real Ubuntu | The CPU does the encoding |
| macOS: switching USB 2 → 3 does not hang, 40 MS/s without losses, latency, recording through VideoToolbox, sleep | A Mac with Apple silicon, the adapter, a VTX | Changes in `wifi_radio.cpp` |
| The macOS package opens on every version from 14.4. Checked only on 26 | Macs with macOS 14, 15 and 27 | Another minimum version |

Behind the requirements: **Q9**. CI does not build the core for arm64 PCs with Ubuntu or Windows.

## Measurements

PC: Windows, i7-11700K, RTX 3060, 60 Hz. T3U Plus adapter on an Intel USB 3.20 port, a real VTX (PAL) on R8. Other conditions are stated separately.

| Metric | Measured | Target |
|---|---|---|
| Latency in parts, 40 MS/s | Median 1.4–1.5 ms, 99 % up to 6.6 ms, also under CPU load with the panel open | Q1: 10 and 30 ms |
| Latency by whole fields | Median 10.4 ms, 99 % 19.5 ms; an eighth less CPU time, because the screen is drawn 50 times a second and not 480 | Q1: 15 and 30 ms |
| Data age under load, simulator | Up to 1.9 ms | Q2: 30 ms |
| Continuous operation | 10 min without restarts, 0.11 % of banks lost. Not measured for longer | Q3: 60 min |
| Channel change | 0.15–0.19 s | Q5: 0.5 s |
| Scan pass | 1.0–1.1 s; 242 passes without false signals | Q7: 3 s |
| Picture pause during auto search | 1.1–1.3 s | Q11: 3.5 s |
| Adapter reconnection, also to another port | Stream 1.8 s after it appears | A3 |
| App killed in the 11th second of a recording | 10.0 s intact in the file | D4: 2 s |

- **Resizing the window** is the only case where the 99 % latency goes beyond the target: 51 ms.
- **Ubuntu** installs and receives on a real 24.04 PC; latency was not measured there. In WSL, in a 400×300 window under load, there are losses without RealtimeKit and none with it.
- **Windows installation:** the adapter goes from Wi-Fi to WinUSB and back without reconnection. On a clean Windows 11 (Windows Sandbox) uninstalling removes everything of ours and nothing else.
- **Android:** the permission, USB 2 → 3, recording, folders and the log were tried on an emulator. On a Pixel 8 Pro (Android 17) the adapter switches to USB 3, reception, recording and screenshots work.

### CPU load

`vrx-cli` with the simulator, 40 MS/s, the process limited to four logical cores. No losses (Q6). The simulator itself takes 0.25 of these.

| Reception | Cores |
|---|:-:|
| One antenna, decoder settings off, 30 dB | 0.38 |
| Two antennas, all settings, 30 dB | 0.47 |
| Same, 2 dB: “Weak signal” is working | 0.62 |
| Recording on the graphics card (NVENC) | + up to 0.1 |
| Recording on the CPU (x264) | + 0.6 |

Demodulation in the “Weak signal” mode takes the most: 0.21 core. With 128-bit registers, as in ARM, the same PC spends 0.43 on it and 0.12 on decoding, so a phone should have a margin. The app with its window takes 0.65 core at 30 dB, 0.17 of it for drawing.

### Weak signal

A recording of a real camera with OSD and added noise; SNR in the filter band, 18 MHz. Specks per field relative to the clean recording:

| SNR | Without the filter | With the filter | “Weak signal” |
|---|:-:|:-:|:-:|
| 8 dB | 7 | 1 | 1 |
| 6 dB | 107 | 5 | 6 |
| 4 dB | 763 | 35 | 19 |
| 2 dB | 3075 | 302 | 51 |
| 12 dB on average, fading | 1419 | 650 | 161 |

- At 16 and 21 dB the picture with and without the filter matches byte for byte, and the OSD letters are intact.
- Compared with Snowcatcher on the same recordings, we have fewer specks at every level. At 10–12 dB its brightness is more accurate.
- OSD is readable down to about 3 dB, sync holds down to −5 dB, and with “Weak signal” down to −9 dB.
- The signal presence threshold `sync_snr` is 2: noise alone gives up to 0.3.
