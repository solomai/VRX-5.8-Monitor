# Metrics

What the log says about how the app runs on a device nobody can sit next to: what held the picture up, what the processing costs and what the filters do. The user sees a short version in the settings, [Diagnostics](../ui.md#picture-smoothness). How a line gets into the log: [log.md](log.md).

| | |
|---|---|
| Counting | [metrics.h](../../core/pipeline/metrics.h): numbers in memory; [probe.h](../../core/analog/probe.h): the time inside a stage |
| The screen | [delay_meter.h](../../core/pipeline/delay_meter.h): latency and when the picture stood |
| The cause | [stutter.h](../../core/session/stutter.h), [stutter.cpp](../../core/session/stutter.cpp) |
| The lines | [journal.h](../../core/session/journal.h), [journal.cpp](../../core/session/journal.cpp) |
| The device | [device.h](../../core/platform/device.h) |
| For the app | `vrx_get_smoothness`, `vrx_view_changed` in [core.h](../../core/include/vrx/core.h) |
| Tests | [journal_test.cpp](../../tests/unit/journal_test.cpp), counting: [pipeline_test.cpp](../../tests/unit/pipeline_test.cpp) |

## Principle

- **The same on every device, always on.** No switches and nothing about particular models: a log that comes from a user already has everything. What a system does not tell is absent, there are no guesses in its place.
- **The threads that receive and process only add up numbers.** Each number has one writer, so there are no locks. Everything that takes time, comparing, looking for a cause, making text, is done by `control`.
- **Only what helps to decide something.** There is no line per bank and no score for the picture quality.

## Reading a log

Start with `problem:`. If there are many, look at the `perf:` line of the same minute, then at `filters:` or `reception:`, depending on the cause.

```
problem: stood 67 ms from 12:53:13.991: demod 45 ms, waited for a core; also usb 30 ms
problem: processor losses 5.1 %, load demod 97 %, decode 20 %
perf: 60 s at 40 MS/s, 5917 MHz, signal 54 s; load demod 31 %, decode 22 %, waited for a core 2 %, longest 1.2 and 0.8 ms; lost nothing; 50.0 fields/s, 50.0 drawn/s, delay 10.4 / 19.5 ms; stutters 2: usb 1, screen 1, longest 67 ms; scans without changes 2, longest 1.3 s
reception: SNR 8/14/22 dB, gain 15-33 dB, broken lines 1.2 %, fades 14, longest 42 ms
filters: weak signal at work 12.0 s, turned on 3 times; specks 41.0 a field; cost channel 12.3, weak signal 9.1, demodulator 4.4, sync 2.4, colour 2.8, noise 1.5, lines 2.8, output 2.3 %
device: cores 4 x 1.80 + 3 x 2.35 + 1 x 2.85 GHz, held at 1.40 + 2.00 + 2.40 GHz, heat severe
```

| Line | What it tells | When |
|---|---|---|
| `problem: stood …` | The picture had no new lines for more than 45 ms: for how long, from what moment, why. `also`: another cause that alone would do half as much or more | At once, 6 in a minute at most. The others are only counted |
| `problem: … losses …` | More than 1 % of banks are lost all the time. The picture may still move, but with holes, and there is no stutter to tell about it. The load is that of the last 10 s | When it begins and when it is over, no matter how many stutters there are |
| `perf:` | Load, losses, frames and latency | Once a minute of viewing, also without a signal |
| `reception:` | SNR: 5 % of the time below the first number, half of it below the second, 95 % below the third. Broken lines: those without a sync pulse. Fades: how many times no line came out of the signal for more than 3 ms | With it |
| `filters:` | How long the “Weak signal” mode was at work and how often it turned on, how many specks were painted over, what each part of the processing costs | With it, if there was a signal |
| `device:` | Cores by their highest frequency, the limit the system has set now, heat | At the start, when it changes (looked at once a minute) and next to `state:` |
| `screen:` | Refresh rate, size, power saving | At the start and when it changes, looked at once a minute |
| `stutters:` | How many since the app was started and why | At the top of a saved log |

- **Load** is the time a stage works on a bank compared with how long this bank lasts. Above 100 % the stage falls behind. `demod` and `decode` can work at the same time, so each has its own.
- **Cost** is the same share, for a part of a stage. It is measured on one bank of 61.
- **`waited for a core`**: the thread had work, but the system was running something else. So this is not about slow code: other programs, heat, power saving.
- **Sooner than a minute:** the first lines come after 10 s, and so do new ones after the channel, the rate or a setting changes. If something was changed twice within these 10 s, the line ends with `something was switched meanwhile`.
- **`scans without changes 2, longest 1.3 s`** at the end of `perf:`: auto search looked around so many times and came back to the same picture, and for so long there was none. Such a scan has no lines of its own. The log has one that takes more than 5 s, ends on another channel, or after which the picture is not back within a second (`signal: lost, not back after the scan`).
- **Single events** say how long they took: `signal: PAL, 0.19 s after the channel changed`, `signal: PAL, after 3.2 s without it`, `adapter: running, after 1.5 s`, `record: …, encoding 4.1 / 16.0 ms a frame` (on average, at most).

## The cause of a stutter

Every stage leaves a trace when something is wrong, with the time and the length. The picture stood from one frame to the next; the traces within this time, and 20 ms before it, are added up for each cause, and the longest wins.

| Cause | Trace | The user reads |
|---|---|---|
| `usb` | A bank came more than 8 ms after it was captured, or banks are missing | USB was interrupted |
| `demod`, `decode` | One step took more than 8 ms, the thread was woken that much later than it could work, or the queue before it dropped old data | The processor was too slow |
| `reception` | Nothing to decode for more than 3 ms: no carrier, or no sync in it | Weak reception |
| `screen` | Lines were ready, and nobody took them for more than 20 ms | The screen was too slow |
| `unknown` | None of these | Unknown cause |

- **The earlier stage** is to blame if the two are close: it delays everything after it. A later one has to be a quarter worse.
- **What a queue dropped** counts only if there is no other trace: it is a consequence.
- **Not a stutter:** the channel, the rate or the source changed, a scan; another adapter was chosen, or the adapter was moved to another port or was gone for more than 2 s (one that comes back sooner to the same port is a bad contact, and that is `usb`); the window is hidden; the signal is gone for more than 250 ms, since then the app says “No signal” (`signal lost 2 times` in `reception:`, also when auto search has started because of it). A stop of the screen right after the window has changed its size, was minimized or went to another workspace is in the log with `the window has just changed`, but is not counted; one longer than 5 s is not even in the log.

## What it costs

| | Measured | Limit |
|---|---|---|
| Processor | 88 ns for a bank, 0.04 % of a core at 40 MS/s (Core Ultra 5 225U, Ubuntu). For the whole pipeline the difference is lost in the noise of the measurement, ±1 % | 0.5 % of a core |
| An hour of viewing without trouble | 30 KB in the log, before these metrics 35 | |
| An hour with a stutter twice a second | 54 KB | 5 MB a file |
| The same, and USB and processor losses come and go all the time | 212 KB | |
| Besides, if banks are lost all the time: the driver's summaries, one a minute | 8 KB | |

The 45 ms, 1 % and the other limits were chosen on a PC and checked by slowing the stages down on purpose. Logs from real devices may move them: they are constants in `stutter.cpp`, `journal.cpp` and `metrics.h`.
