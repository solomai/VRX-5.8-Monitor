# UI

Rules of look and behavior. Requirements: [prd.md](prd.md). The exact texts are in the QML files and the dictionaries in `app/assets/i18n`.

## Principles

- **One screen.** The picture takes the whole window, with a single bar below it: channel, auto search, screenshot, recording, full screen, settings.
- **The app decides by itself** whatever it can. A new feature should first work automatically, then go into the settings, and only as a last resort onto the main screen.
- **Nothing over the edges of the picture:** the drone's OSD is there. Only a [message](#messages-and-warnings) may cover it, for a few seconds. Video is never cropped or stretched.
- **The same look on every OS.** The system provides the window frame, the folder picker, the language and the scale.
- **The shape of the window determines the layout,** not the OS.
- **A message says what to do** and has at most one action. Error codes go to the log, and so does the message itself, in English: `user got message "…"`. A new one has to get there too, see the [rules](architecture/log.md#rules-for-new-code).

## Main screen

- **Channel** shows the name, frequency and level; tapping it opens the [map](#channel-map).
- **Screenshot and recording** work without dialogs and are followed by a short message with the “Show file” action. While recording, the button is a time counter; with pre-recording it starts from the buffer length right away. After the signal is lost, “Record” stays active as long as there is video in the buffer.
- **Settings** shift the picture so that changes are visible at once. It is one list without tabs: picture, recording, reception, adapter, language. Decoder, indicators, recording quality and diagnostics open in the same panel. The app version closes the list: the number and, if this is not a release, the commit on the next line.
- **Narrow or vertical window:** the control bar has two rows.
- **Full screen:** the controls appear for 3 s on mouse movement or touch. The recording counter and weak reception sit on the black bars; if there are no bars, as a badge at the bottom.

### Indicators

Short figures beside the picture, in a window and in full screen. The user chooses them in the settings, and I hides or shows them all.

| Group | Label | Shown as | On by default |
|---|---|---|:-:|
| Signal | Channel | R8 5917 MHz | yes |
| | Signal level | bars, 31 dB | yes |
| | Standard | PAL | |
| Stream | FPS | 50 fps: fields, so 50 in PAL and 60 in NTSC | yes |
| | Delay | 11 ms | |
| | USB losses | loss 0.0 % | |

- **Never over the picture.** They are a column on the left or a line above, whichever leaves the picture larger. So the black bars are used first; where they are too small, the picture moves, and only then gives up what is missing: 3 % on a screen without bars.
- **A line that does not fit** becomes two, one per group.
- **Only figures:** no colors for a state and no recording counter, warnings are separate. Without a signal there is a dash.

### Messages and warnings

One plate for all of them: an icon, what happened, what to do, one action. It is always in the bottom right corner of the picture, above the control bar, in any window and in full screen, whatever lies under it. The picture neither moves nor shrinks.

| What | Plate | After it |
|---|---|---|
| **Short message** | 4 s, 8 s for a failure | – |
| **Warning:** low disk space (under 30 min of recording, until it is over 35), not enough CPU, USB losses, in this order | 6 s | While the cause remains: a mark on the settings button, with a number if there are several. In full screen it is a round mark in the same corner, a tap brings the plate back |

- **One plate at a time:** a short message goes first, warnings wait for their turn.
- **A warning that comes back within a minute** shows only the mark, if its plate was there for at least 3 s. A stream restart does not end a warning.
- **The settings** list the current warnings at the top of every page, and the most important one does not scroll away if there is room; a tap opens the page that helps. While they are open, warnings have no plate; those not shown yet get it after closing.

### Auto search

| State | Button | On screen |
|---|---|---|
| Off | “Auto search” | Picture |
| On | Blue border, countdown to the scan | Picture |
| Scanning, there was a picture | “Stop” | Dimmed frozen frame, warning, progress |
| Scanning, there was no picture | “Stop” | “Looking for a transmitter”, progress |
| Recording or the map is open | “Auto search, paused” | Picture or map |

How the mode interacts with the channel, the map and recording: [session](architecture/README.md#session).

### Weak reception

- An amber frame around the picture without text, and “R8 weak” instead of the frequency. When the signal is gone completely, “No signal” replaces the frame.
- The settings have only the sound, off by default: otherwise it would go off every time the drone is powered down after landing. The dB threshold is not shown.
- The name deliberately differs from “Weak signal” in the decoder: that one is a way of processing the picture.

## Channel map

- **Opens over the picture:** as a window up to 900 wide, and over the whole area on a smartphone or in a small window. The rest of the picture is dimmed.
- **All 48 channels without scrolling.** In a wide window the bands are rows, in a vertical one they are columns.
- **Cells do not change places and are not highlighted on update,** otherwise the screen flickers. Only the state changes.
- **The progress bar** moves with the pass and repeats while the map is open.
- **To close the map without a choice,** use the cross, Esc or a tap outside it.

| State | Cell |
|---|---|
| Video | Green, level bars |
| Adjacent channel of the same transmitter | Dull, ≈ |
| Digital video | Purple, HD. Going to the channel shows an explanation that the app does not display it |
| Wi-Fi | Amber, Wi-Fi icon |
| Wi-Fi not heard for 45 s | Dull, the same icon; after 3 min the cell is quiet |
| Quiet | Plain |
| Not checked yet | Outline only |
| Current channel | Blue border over any state |

**Spectrum** is the second view of the map: level above noise in dB, channels at their frequencies below the graph. The colors and the progress bar are the same. Only a video signal can be tapped: the channel names are too small for a finger. In a vertical smartphone window the graph is split in two. There is no waterfall, no peak hold and no graph settings.

## Settings pages

- **A group is a frame** with its name on a strip, the same on every page.
- **A switch on the strip** turns the whole group off: filters, enhancements, indicators. Its rows go dull and keep their own marks for when it is on again.
- **A check mark** is an item of such a group, **a round mark** is one of several, **a switch in a row** is a setting of its own. A row with a mark can be pressed anywhere.

### Picture smoothness

The first group on the Diagnostics page. It answers one question: does the picture go smoothly, and if not, why. It appears once there has been a picture.

- **The answer is first:** “The picture runs smoothly”, “The picture is smooth now” or “The picture stutters” with the cause and what to do. It is about the last minute: two stutters in it, or losses that go on right now. One stutter is not a reason to worry. While auto search looks around for a moment, the answer stays: the picture will be back.
- **How often** it has happened since the app was started, by causes: USB, the processor, reception, the screen. The bars have one neutral color: they compare, they do not warn. If there is one cause and it is already named above, only the number remains.
- **A button** only if something in the settings helps, the same as in the warning about the processor.
- **Processor headroom:** large, small or none. Hidden when the processor is the cause.
- **Lost reception and frames missing from a recording** are there only if there were any.
- **No graphs, percentages or milliseconds.** Those who need them have the group below and the log, where the same stutters are with their time.

## Decoder settings

Labels describe the result, not the algorithm.

Three groups. Filters take out what does not belong in the picture, enhancements make a good picture look better, reception sets up the receiver.

| Group | Label | Field in `core.h` |
|---|---|---|
| Filters | Clean text and color | `comb` |
| | Noise reduction | `noise_filter`, unavailable without `comb`, so it comes right after it |
| | Remove specks | `sparkles` |
| | Weak signal | `weak_signal`, the most expensive for the CPU |
| | Hide glitches | `hold_torn` |
| Enhancements | Smooth lines | `smooth_lines` |
| | No break in motion | `whole_fields`, 10 ms of latency |
| | Automatic levels | `auto_levels` |
| Reception | Gain, receivers, stream rate | |

The core does not know about the switches of the groups: it receives all the fields of a group that is off as off.

## States without a picture

| State | Title | Button |
|---|---|---|
| No adapter | Connect the adapter | – |
| The adapter is starting | Starting the adapter | – |
| Windows: another driver | Driver needed | Install |
| Ubuntu, Android: no rights | No access to the adapter | Allow |
| The driver change has not taken effect yet | Reconnect the adapter | – |
| USB 2 only | The adapter runs as USB 2 | – |
| Busy | The adapter is busy | – |
| Does not start | The adapter does not respond | – |
| Internal failure | Reception has failed | – |
| First search | Looking for a transmitter; after an empty pass “No transmitters found” | Stop |
| Repeated scan * | Scanning channels | Stop |
| Digital video on the channel | Digital video on R2 | – |
| Signal lost * | No signal on R8 | Auto search |
| Stream hung * | Restarting | – |

\* As a card over the dimmed last frame, if there was one. The rest are on an empty background.

If the PC is connected to the network through this adapter, the explanation next to “Install” and “Allow” starts with that. On a phone the explanations differ, the titles are the same.

## Controls

- **Keys:** F11 or F full screen (only F on macOS, where the system takes F11), S screenshot, R recording, A auto search, C channels, G spectrum, I indicators, ↑ ↓ neighboring found transmitter, Esc back (“Back” on Android). On the map the arrows move the selection and Enter goes to the channel. Letters are bound to physical keys, not to the keyboard layout.
- **No text fields:** an on-screen keyboard is not needed.
- **Tooltips** only repeat the labels: touch screens have no hover.
- **The minimum window** is 720 × 480 logical pixels. On Android `SafeArea` provides the margins around cutouts.

## Style

The values are set in `app/qml/Theme.qml`.

| Element | Value |
|---|---|
| Background, panel, element | `#0F1114`, `#181B20`, `#262B33` |
| Text, secondary text | `#F3F5F7`, `#A8B0BC` |
| Accent | `#5AA9FF` |
| Signal, warning, recording | `#3FCF8E`, `#F5B544`, `#FF6B6B` |
| Digital video, scan progress | `#B9A5FF`, `#8CC7B0` |
| Cells: video, digital, Wi-Fi | `#17503A`, `#3A3163`, `#553C12` |
| Silent Wi-Fi: icon, cell | `#A8854A`, `#372F20` |
| Font | Inter 12 / 14 / 17, digits of equal width; the version 15, its commit 13 |
| Spacing, corner radius | multiples of 4; 8 |
| Element height | 44, 48 on Android |

- **Dark theme only.** Text contrast is at least 4.5:1 ([WCAG](https://www.w3.org/WAI/WCAG22/Understanding/contrast-minimum.html)).
- **Color is never the only sign:** a state also has an icon, bars or text.
- **No translucency or blur over the video:** those areas would have to be redrawn with every part of a frame. The video shader dims the picture.
- **Animation** only for switches and progress bars.
- **Custom controls** based on the Qt `Basic` style: it is the lightest and the same on every OS.
- **Icons** are Lucide (ISC). What the license rules out: [constraints](constraints.md#licenses).

## Languages

- **One language is one file,** `app/assets/i18n/vrx_<language>.ts`. The app lists all the embedded dictionaries by itself; the code does not change.
- **The installers have their own texts:** `installer/windows/text/<Language>.nsh` (the language also has to be added to `vrx.nsi`), and for Ubuntu, lines in `vrx.desktop` and `org.vrx.setup.policy`.
- **The key is the English text** in `qsTr()`. An unfinished translation stops the build.
- **A message on a plate:** the first sentence says what happened, the rest what to do. The plate shows them apart, so a translation keeps the full stop between them.
- **Plural forms** go through `%n`; do not assemble sentences from parts.
- **Length:** leave 40 % spare room for labels; longer texts wrap and are not cut off.
- **Not translated:** channels (R8), PAL / NTSC, USB 3, HDZero, folder names: they are shown as on the disk.

## How to see a state without an adapter

In the development build: `vrx --sim`, a substitute adapter state `--do "state:…"`, the phone look `--mobile --size 360x786`, a window snapshot `--shot file.png`. All `--do` steps are described in `app/cpp/steps.h`.
