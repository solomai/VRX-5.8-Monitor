# Product Requirements Document

A receiver app (VRX) for analog 5.8 GHz FPV video based on the RTL8812BU/8822B USB adapter.

Source of requirements: [brd.md](brd.md). How it is built: [architecture](architecture/README.md). Look and behavior: [UI](ui.md). External facts: [constraints](constraints.md).

Terms: **FPV** – flying by the picture from the drone's camera; **VTX** – the video transmitter on the drone; **OSD** – flight data (battery, link, time) over the picture; **SNR** – signal level above noise; **HDZero** – a digital video link system with its own VTXs.

## 1. Decisions

| # | Decision | Basis |
|---|---|---|
| 1 | Release 1 receives analog video (PAL / NTSC) on all 48 channels | BRD |
| 2 | HDZero is an optional intention: nothing is decided, [further analysis](constraints.md#hdzero) comes first. Release 1 does not depend on it | BRD |
| 3 | Current data matters more than complete data: when the app falls behind, it drops old data | BRD |
| 4 | The product license is GPL-2.0-only | Agreed |
| 5 | Purpose: viewing and recording. The product is not positioned for piloting | Agreed |
| 6 | One active adapter; the architecture does not rule out several | Agreed |
| 7 | UI in Qt 6 Quick, core in C++20 | Agreed |

## 2. Scope

| | Contents |
|---|---|
| **Release 1** | x64 PCs and laptops: Windows 10 (1809+) and 11, Ubuntu 24.04+; arm64 smartphones and tablets with USB 3: Android 9+; Macs with Apple silicon: macOS 14.4+; TP-Link Archer T3U Plus on USB 3 |
| **Optional** | HDZero |
| **Phase 2** (accounted for in the architecture) | arm64 PCs and laptops with Ubuntu or Windows. Starts with reception and a decoder speed measurement |
| **Potential** (accounted for in the architecture) | Raspberry Pi 5 |
| **Out of scope** | Other digital systems (DJI, Walksnail, OpenIPC); transmitting; using the adapter as Wi-Fi during reception; automatic recording on signal; Raspberry Pi 4 |

Other RTL8812BU/8822B adapters have the same chip. The ones [listed in the readme](../readme.md#adapters) receive analog video in similar projects, but release 1 is tested only on the T3U Plus.

## 3. Main scenario

1. The user installs the app from a single package, plugs the adapter into a USB 3 port and starts the app.
2. The app prepares the adapter, looks for a transmitter, goes to the strongest signal and shows the picture, all by itself.
3. If there are several transmitters, the user turns on auto search or picks a channel on the map.
4. When needed, the user takes a screenshot, starts recording or goes full screen.

Later launches open the last channel without any action.

## 4. Functional requirements

**M**: mandatory for release 1. **S**: desirable, can be postponed.

### Adapter

| ID | Requirement | |
|---|---|:-:|
| A1 | Finds the adapter at startup and when it is plugged in while running. Identifies it by the chip, not only by the USB ID | M |
| A2 | Switches the adapter from USB 2 to USB 3 by itself. If that fails, names the reason and what to do | M |
| A3 | Restores reception after a stream hang, an adapter reconnection or PC sleep without user action | M |
| A4 | At startup checks the driver (Windows), access rights (Ubuntu) or the USB permission (Android) and offers a one-button fix | M |
| A5 | If there are several adapters, lets the user choose one | S |

### Reception: common

| ID | Requirement | |
|---|---|:-:|
| C1 | A map of all 48 channels with name, frequency and state: video with its level, an adjacent channel of the same transmitter, Wi-Fi, quiet. It opens over the picture, and all channels are visible without scrolling. While it is open, the app scans continuously and updates a cell as soon as its channel is measured; there is no live video during that time | M |
| C2 | Tapping a cell goes to that channel and closes the map without waiting for the pass to end. Closing without a choice returns to the previous channel | M |
| C3 | Remembers the last channel and the settings. Auto search is off after startup | M |
| C4 | Combines the signals of the adapter's two receivers | M |
| C5 | Automatic gain | M |
| C6 | Manual gain and receiver choice (both, first, second) in the settings | M |
| C7 | Auto search: a mode turned on and off by a button on the main screen or a key. Scans all channels, goes to the strongest signal and repeats this 2, 5, 10, 15, 30 (default) or 60 s after the end of the previous scan | M |
| C8 | Auto search picks only channels with confirmed video. It moves to another transmitter only if that one is stronger by at least 6 dB | M |
| C9 | One file holds video from one channel only, without scanning pauses. Opening the map or going to another channel stops the recording, saves it and shows a message; it does not resume by itself. Auto search pauses while recording | M |
| C10 | During a scan the frozen frame is dimmed, with a warning and progress on top of it | M |
| C11 | After auto search is turned off, even mid-scan, the last active channel stays; if no transmitter was found, the channel from before it was turned on. Choosing a channel manually turns auto search off. While the map is open, auto search does not change the channel | M |
| C12 | While there is nothing to show, auto search scans without pauses: right after it is turned on and when there has been no signal for over 2 s. The app looks for a transmitter the same way on first launch, but the mode does not turn on after a find. If that search is stopped, R1 stays with no signal; it is not saved as the last channel (C3) | M |
| C13 | Spectrum: the second view of the channel map. Level above noise in dB over 5340–5960 MHz without gaps, with channels at their frequencies below the graph. Video and Wi-Fi are labeled. Tapping a video signal goes to its channel | M |

### Reception: analog

| ID | Requirement | |
|---|---|:-:|
| N1 | Color PAL and NTSC with automatic standard detection | M |
| N2 | 48 channels: Raceband, Fatshark, Boscam A / B / E, Lowband | M |
| N3 | Auto stream rate: 40 MS/s, falling back to 20; manual choice in the settings | M |

### Data freshness

| ID | Requirement | |
|---|---|:-:|
| T1 | Queues between processing stages are short. If the app cannot keep up, the oldest data is dropped | M |
| T2 | After a pause or overload, display continues from the current moment; the backlog is not played back | M |
| T3 | The decoder knows about missing data and keeps sync without a restart | M |
| T4 | USB losses and losses from lack of CPU are counted separately and shown in the diagnostics | M |
| T5 | If the CPU constantly cannot keep up, the app advises what to turn off: first pre-recording (D9), then “Weak signal” (V9), then to close other programs | S |

### HDZero

| ID | Requirement | |
|---|---|:-:|
| H1 | The channel map marks digital video (HDZero, DJI) and explains that the app does not show it | S |

There are no other requirements; [further analysis](constraints.md#hdzero) will define them.

### Viewing

| ID | Requirement | |
|---|---|:-:|
| V1 | The picture appears in parts right after decoding, without waiting for a full frame, or field by field without a seam between them (V12) | M |
| V2 | Video takes all the available area, keeps its proportions and scales with the window. Full screen is available | M |
| V3 | The layout adapts to a portrait or landscape window. Rotation and resizing do not interrupt reception or recording | M |
| V4 | The channel and signal level are visible on the control bar, stream losses only when things get worse. The user chooses which indicators to see beside the picture, never over it: channel, signal level, standard, FPS, delay, USB losses. They can be hidden, warnings stay | M |
| V5 | “No signal” and “Restarting” are shown explicitly. A frozen frame is dimmed and never passed off as live | M |
| V6 | The screen does not turn off while there is a picture | M |
| V7 | The user chooses the 4:3 or 16:9 format | M |
| V8 | Video correction: brightness, contrast, saturation, reset. Takes effect at once, also in recordings and screenshots | M |
| V9 | Decoder settings: clean text and color, smooth lines, noise reduction (only together with clean text and color), weak signal, hide glitches, automatic levels. Each is switched separately, takes effect at once, adds no frames of latency and is on by default | M |
| V10 | Speck removal (sparkle repair): white and black specks of a weak signal are restored from neighboring points of the line. Same conditions as in V9 | M |
| V11 | Weak reception warning: when SNR drops below 9 dB, a frame appears around the picture and the word “weak” next to the channel. Works only after 2 s of good reception, stays silent during scanning and on the map, does not get into recordings or screenshots. A beep once a second, up to 10 times, off by default | M |
| V12 | “No break in motion”: a field is shown as a whole, so that in motion the new and the old picture do not meet on the screen. Costs 10 ms of latency, can be turned off, on by default | M |

### Recording and screenshots

| ID | Requirement | |
|---|---|:-:|
| D1 | Recording to MP4 with one button or key, at the signal's own resolution and frame rate | M |
| D2 | H.264 codec. Hardware encoding if available, otherwise software. On Android the system does the encoding | M |
| D3 | Recording does not slow down viewing: if resources run short, the recording loses frames | M |
| D4 | After an app crash no more than 2 s of the recording is lost | M |
| D5 | PNG screenshot with one button or key, also while recording. Saves the frame at the moment of the press. Unavailable without a live picture | M |
| D6 | Default folders for videos and screenshots follow the platform. The user can choose others, separately for each, if the platform allows it; if not, the folder rows are inactive and the limitation is described in `readme.md`. Low disk space warning | M |
| D7 | Recording quality: high 8 Mb/s (default), medium 4, low 2, with the approximate size of an hour of recording. Applies from the next recording | M |
| D8 | A long recording is split into files smaller than 4 GB (the FAT32 limit) | S |
| D9 | Pre-recording: the recording starts with the last seconds before the press. Off (default), 2, 5, 10 or 15 s. After signal loss the buffer is kept; changing the channel clears it | S |
| D10 | Signal loss does not stop the recording. After 60 s without a picture it stops, is saved and shows a message. A PAL / NTSC standard change also stops the recording | M |

### Installation

| ID | Requirement | |
|---|---|:-:|
| I1 | Windows: one installer sets up the app and the driver, without Zadig or a terminal | M |
| I2 | Ubuntu: one `.deb` sets up access to the adapter | M |
| I3 | Asks for consent before replacing the driver and warns if the PC is connected to the network through this adapter. Does not affect adapters with other chips | M |
| I4 | Uninstalling returns the adapter to normal Wi-Fi operation | M |
| I5 | Installation and operation need no internet | M |
| I6 | The Windows installer, app and driver are signed with a certificate | S |
| I7 | Android: one APK, no root | M |
| I8 | macOS: one `.dmg`, no driver | M |

### UI and diagnostics

| ID | Requirement | |
|---|---|:-:|
| U1 | One screen with the picture. Settings in a side panel that shifts the picture; the channel map over the picture | M |
| U2 | Every error explains what to do next | M |
| U3 | The main actions are available by mouse, keyboard and touch | M |
| U4 | UI languages: English, Ukrainian and 21 EU languages: Bulgarian, Czech, Danish, German, Greek, Spanish, Estonian, Finnish, French, Croatian, Hungarian, Italian, Lithuanian, Latvian, Dutch, Polish, Portuguese, Romanian, Slovak, Slovenian, Swedish. The default is the system language if there is a dictionary for it, otherwise English. Chosen in the settings without a restart | M |
| U5 | USB check (about 20 s) with a verdict on whether the port is suitable | M |
| U6 | Log export as one file without personal data | M |
| U7 | A new language is added as a dictionary file, without code changes. A string without a translation is shown in English | M |
| U8 | Short messages and warnings look the same and appear in the same place in every window, also in full screen. They may cover the picture for up to 8 s; after that a warning stays only as a mark until its cause is gone | M |
| U9 | The settings and the log show the app version; a build that is not a release also shows its commit | M |
| U10 | When the picture stutters, the app finds out why: USB, the processor, reception or the screen. The settings say it in plain words, the log with the time and the numbers, the same on every device. Collecting this costs ≤ 0.5 % of a core | M |

## 5. Non-functional requirements

The numbers are targets. Status: [measurements](architecture/README.md#measurements), [still to confirm](architecture/README.md#still-to-confirm).

| ID | Metric | Target |
|---|---|---|
| Q1 | App latency: from receiving data over USB to handing it to the screen | median ≤ 10 ms, 99 % ≤ 30 ms; with V12 median ≤ 15 ms |
| Q2 | Age of the oldest unprocessed data when the app cannot keep up | ≤ 30 ms, does not accumulate |
| Q3 | Continuous operation without user action | 60 min |
| Q4 | Recovery after a stream hang | < 0.5 s |
| Q5 | Channel change | < 0.5 s |
| Q6 | Minimum CPU | x64 with AVX2, 4 cores; for Android, reception on a phone will determine it |
| Q7 | One pass over all 48 channels | ≤ 3 s |
| Q8 | From starting the installation to the picture | ≤ 5 min |
| Q9 | OS-specific code only in platform adapters | the core also builds in CI for macOS and arm64 |
| Q10 | Analog reception does not depend on HDZero | the app is fully functional without HDZero code |
| Q11 | Auto search: from the press to the picture, and the picture pause during a repeated scan | ≤ 3.5 s |

## 6. Constraints and risks

| Constraint or risk | What we do about it |
|---|---|
| USB 3 is mandatory, and some ports make the stream hang | Recovery (A3), port check (U5), advice to change the port |
| On Windows and Ubuntu the adapter does not work as Wi-Fi while the app's access is in place | Consent (I3), restoring (I4) |
| Windows Update may bring back the Realtek driver | Check at startup, “Install” button (A4) |
| Auto search interrupts the picture: about 4 % of the time at a 30 s interval, over a third at 2 s | Countdown on the button, a note next to the short intervals. Only a second adapter could avoid the pauses |
| Pre-recording encodes all the time | Pre-recording is off by default |
| H.264 patents may require licenses for distribution | Find out before the public release |
| SmartScreen and Defender may block an unsigned installer | Certificate (I6) |
| macOS stops the first launch of an app without a paid Apple signature | The steps in `readme.md` |
| Dependence on a single chip and on `waybeam-sdr`, which changes often | IQ source interface, pinned commit |
| HDZero: closed codec, unknown position of the rights holder | [Further analysis](constraints.md#hdzero) before any decision |

## 7. Release 1 acceptance

Needed: VTXs with PAL and NTSC cameras, two identical VTXs, a 5 GHz Wi-Fi router, and for the phone a USB-C converter with USB 3 lines.

- All M requirements are met on Windows 10, Windows 11, Ubuntu 24.04, Android and macOS.
- Q1–Q8 and Q11 are measured on the T3U Plus on at least two PCs with different USB controllers, on an Android smartphone and on a Mac. CI confirms Q9.
- Recordings open after both a normal stop and a crash.
- On every platform, files are saved both to the default folder and to a freely chosen one, also after an app restart (D6).
- When the VTX is turned off during recording, the recording goes on, stops after 60 s, and the file opens (D10).
- The map shows a powered VTX as video on one channel and a router under load as Wi-Fi. A VTX appears on it within ≤ 3 s and disappears within ≤ 6 s after being turned off. The spectrum shows the same signals.
- The weak reception warning (V11) triggers as the VTX is moved away, before the picture disappears. Until a VTX is turned on, it stays silent.
- Auto search finds the channel of the powered VTX and not an adjacent one, also when the VTX is right next to the adapter. With two identical VTXs it shows the nearer one, and moves to the other when they are swapped.
- A person who has not seen the product gets the picture, finds a second transmitter, changes the channel, takes a screenshot and makes a recording without help.

## 8. Unscheduled candidates

Not in the BRD: auto-update, OBS / RTMP output, several adapters (a second one could scan without stopping the picture), a spectrum around the current channel while viewing.
