# Business Requirements Document

Product: a 5.8 GHz video receiver (VRX) based on the RTL8812BU/8822B USB adapter (TP-Link Archer T3U Plus).

## How to read the requirements

| Mark | Meaning |
|---|---|
| no mark | Mandatory for the first release |
| **Optional** | The first release does not depend on it |
| **Phase 2** | Right after the first release; the architecture accounts for it |
| **Potential** | Outside the first release, but the architecture and approaches must account for it |

## Platforms

- The adapter connects to the host over USB 3.x.
- **Host:** an x64 desktop PC or laptop; a Mac with Apple silicon; a tablet or smartphone with a USB 3.x port. Phase 2: ARM PCs and laptops. Potential: Raspberry Pi 5 with a physical USB 3.x port.
- **Operating system:** Windows, Linux (Ubuntu), Android, macOS.

## Reception

- Support for all 48 channels and fast scanning for active video streams.
- Auto scan, easy to reach in the UI: periodically looks for the strongest signal.
- Manual mode: scanning that shows all the channels found and lets the user switch to any of them.
- Spectrum display in the UI.
- A warning to the user about a weak signal.
- Optional: HDZero support, possibly as a plugin.

## Video

- Maximum efficiency of the whole system and minimum latency. If the app cannot keep up, old data is dropped and only current data is processed.
- Video scales to the available window size.
- Correction settings for the received video.
- Video recording in H.264.
- Quick screenshot.
- The default path for saving videos and screenshots is determined for each platform: Windows, Linux (Ubuntu), Android, macOS.
- The user can choose another location if the platform technically allows it. If not, the corresponding UI elements are inactive, and the limitation is described in `readme.md` for that platform.

## Interface and installation

- The app has a graphical interface designed for different hosts and operating systems.
- Easy to install and use.
- Screen rotation (portrait and landscape) for tablets and smartphones.
- Interface languages: Ukrainian, English and 21 more EU languages, without Irish and Maltese. Dictionaries are organized so that other languages can be added later.
