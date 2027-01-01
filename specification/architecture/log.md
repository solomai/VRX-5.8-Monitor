# Log

How a line gets from a thread of the app into the log file without holding that thread up, and why it is still there after a crash. What to look for in the log: [Architecture](README.md#log).

| | |
|---|---|
| Core code | [log.h](../../core/log/log.h), [log.cpp](../../core/log/log.cpp): the interface, the `vrx-log` thread, the files |
| | [arguments.h](../../core/log/arguments.h): copying the arguments, checking the format |
| | [queue.h](../../core/log/queue.h): the queue |
| | [losses.h](../../core/log/losses.h): the summary of lost banks |
| | [crash.cpp](../../core/log/crash.cpp): exceptions, signals, Windows errors |
| Chip driver | [driver_log.h](../../third_party/config/driver_log.h), [android_log.h](../../third_party/config/android_log.h) |
| For the app | `vrx_log`, `vrx_log_flush`, `vrx_save_log` and `vrx_config.log_about` in [core.h](../../core/include/vrx/core.h) |
| Tests | [log_test.cpp](../../tests/unit/log_test.cpp), [driver_log_test.cpp](../../tests/unit/driver_log_test.cpp), races and memory: `tests/sanitize.py` |

## Principle

At 40 MS/s a bank of samples comes every 205 µs. If the thread that receives it also made the text and wrote the file, it would sometimes wait for the disk, and banks would be lost. So the work is divided:

- **The thread that writes a line** copies the arguments into a queue in memory, and that is all.
- **The `vrx-log` thread** does everything that takes time: text, filter, file. The [thread table](README.md#threads-and-queues) calls it `log`.

A line costs an urgent thread about 0.5 µs, any other thread about 3 µs, because that one may also have to wake `vrx-log` (median, Core Ultra 5 225U, Ubuntu). When the calling thread did all the work itself, a line took about 12 µs, and while the log was being saved for the user, one in a hundred took 13 ms or more.

![Log: from a call to the file](log.svg)

## The way of a line

1. **Copy.** `log::add("record: %u kb/s", kbps)` takes the next place in the queue and puts there the time, the address of the format and the values of the arguments. Strings are copied whole, since the original may be gone by the time `vrx-log` gets to them. No text is made here.
2. **Waking.** If `vrx-log` sleeps, someone has to wake it. An ordinary thread does it at once, an urgent one leaves it to `control` ([below](#who-wakes-vrx-log)).
3. **Text.** `vrx-log` takes the lines in the order of their places and calls `snprintf` with the copied arguments. The time in the log is that of the event, not of the writing.
4. **Filter and summaries.** The filter removes MAC addresses, serial numbers, the user name and the home folder. The same line many times in a row becomes one line and a count: `... and 3 more of the same`.
5. **File.** Everything that was ready goes to the file in one write. Only then are the places in the queue free again.

The compiler checks the format against the arguments, so a wrong `%d` does not build. This matters more than with an ordinary `printf`: the mistake would show up later and in another thread.

## The queue

1024 places of 512 bytes, one for the whole process. Many threads write, one reads.

- **No lock.** A thread takes a place by moving one atomic counter. With a mutex, a thread the system has just paused would hold up all the others, including `usb`.
- **Long lines.** The arguments have 456 bytes in the place itself. If they need more, the line gets memory of its own.
- **Full queue.** The new line is lost, nobody waits. The log then says `log: 12 lines lost, the queue was full`. Of our own lines only `core: stopped` waits for a place, up to 200 ms: without it the next start would report a crash.
- **A line that is not finished** stops the reader, not the writers: `vrx-log` waits for it to keep the order.

## Who wakes `vrx-log`

A wake-up is a system call and costs more than the copy. So threads that must not be late do not do it.

| Who writes | Who wakes | In the file |
|---|---|---|
| An ordinary thread: `control`, `encode`, `writer`, `gui` | It does | at once |
| An urgent one: `usb`, `demod`, `decode`, `scan`, `render` | `control`: `log::tick()` every 50 ms while a source is open | within 50 ms |
| An urgent one, but `control` is stuck | `vrx-log` wakes by the clock 150 ms after the last `tick()`; from then on urgent threads ring themselves | within 150 ms |
| An urgent one, no source is open | It does: `control` said with `tick(true)` that it is going to sleep | at once |
| An urgent one, half the queue is full | It does, once | at once |
| Anyone before the process ends | `flush()` | when it returns `true`; `false`: the disk did not make it in time or refuses, or a line of this thread did not fit into the queue, or the disk did not take someone's line after this thread gave its first one. This is told once, and a `flush()` that ran out of time has not told it yet |

- **A thread is urgent** if it asked for the priority `High` or `Highest` (`platform::urgent()`). There is no separate list.
- **The bell** (`platform::Bell`) is a pipe, on Windows an event. A signal handler may ring it, and a ring is not lost if `vrx-log` is only about to fall asleep.
- **`vrx-log` does not trust the ticks.** An urgent thread stays silent because `control` promised to come back, and `control` may be stuck, for example while a hung driver stops. So as long as the promise holds, `vrx-log` sleeps no longer than until its end: 7 to 10 wake-ups a second while a source is open, also if the app only waits for an adapter; none when it is closed.
- **`flush()` waits for the file,** so it has a limit: 200 ms at the exit, for each of the three places that call it there, and 50 ms when Android moves the app to the background. The threads that receive and process never call it.

## Chip driver

The driver is third-party code that prints with `fprintf`, also from `usb` when it reports lost banks. We do not change it. The build adds a header to its sources, and there `fprintf` becomes the same copy into the queue. Only a line printed in parts, and there are few of those, is put together in the calling thread first.

What the driver prints in other ways goes into a pipe, which the `vrx-driver` thread reads. This thread holds nobody up, so with a full queue it waits for a place instead of losing the line. The way through the pipe is longer: if the driver prints `devourer [W]` and right after it, within a fraction of a millisecond, a line with `fprintf`, the two change places in the log.

`vrx-log` does not write all of the driver's lines as they are:

| Lines | What happens to them |
|---|---|
| Lost banks, up to hundreds a minute, and the pulses by which the chip frees a stuck packet | One summary: `stream: lost 62 banks in 5 runs: skipped 14, late 1, RX DMA pulses 2, since 12:30:45.678`. The first one comes a second after the loss. While a source is open the next ones are at least a minute apart; when it closes, the rest is written at once |
| Details, `devourer [I]`, about 60 each time the adapter opens | The last 200 wait in memory. They get into the log, under `details: the last 42:`, if the adapter did not open (once for each reason, not at every attempt), did not get to USB 3, the stream stopped by itself or the program crashed. After a successful opening they are forgotten |
| What is said at every start or channel and does not concern us (`kUsual` in `log.cpp`): the lock file Android has no place for, channels outside the range for transmitting, the chip that will free a stuck packet itself | Details too |
| Pieces of the firmware that reached the chip, `bulk_send … OK` | Not kept: one that did not is an error |
| Warnings and errors, `devourer [W]`, `devourer [E]` | Written, but the same one within a minute counts as a detail |
| Others | Written as they are |

Our own code has details too, `log::detail()`: the steps of the switch to USB 3 and the whole list of USB devices on Android. If all goes well, one line is enough: `adapter: from 1-1 to 2-1, USB 3`.

`VRX_DRIVER_LOG=1` sends all of the driver's lines to stderr, past the log.

## Files

- **`vrx.log` and `vrx.1.log`,** up to 5 MB each. When the first is full, it is renamed to the second, and the old second one is gone. After a crash the open file is not closed and the files are not changed any more: the thread that crashed may be writing there, and its reason could disappear together with the old file.
- **A start** begins with a line of dashes as wide as the time, `-----------------------`, so that in a long file it is easy to see where the next run begins. Under it are the version and the commit, then the system and the processor, then `core: started`. The end of the work is `core: stopped`.
- **If the next file cannot be opened,** for example because the folder is gone, the log tries again once a second as long as there are lines.
- **A slow disk.** `vrx-log` measures each write and each change of files. If one takes more than 200 ms, the log says so as soon as the disk lets it: `log: slow disk: 3 waits over 200 ms, the longest 1840 ms at 12:30:45.678`, where the time is when the longest one began. This comes at once the first time, then not more often than once a minute, and at the exit. An ordinary write takes a few µs, and even on a processor that is completely busy no more than about 30 ms, so the cause is the disk and not the load. Around that time other things may have waited for the same disk too: recording, screenshots.
- **If there is no `core: stopped`** after the previous start, the new one adds `core: the previous run did not finish`.
- **Saving for the user** (U6): `log::save()` puts the versions, the metrics, the `state:` line and both files into one. The same line of dashes is between them, also if the older file begins in the middle of a run. It writes to a file next to the chosen one and renames it at the end, so if there is no space, the previous file stays as it was. Threads that write lines do not notice it. If the lines come faster than the disk takes them, `vrx-log` lets go of the files only for an instant, so whoever needs them for something else says so first (`hold()` in `log.cpp`), and `vrx-log` waits. If the disk hangs, saving gives up after a second.
- **If the system does not give a thread for `vrx-log`,** nothing else of the core starts either, and the log has to say why. Then whoever writes a line also takes it to the file.

## Crash

`watch_crashes()` catches exceptions nobody handled, `abort()` and faults in any library of the process.

1. The thread that crashed puts the reason into memory set aside in advance and rings. This happens in a signal handler, on Windows in an exception filter: no memory is allocated there and no locks of ours are taken, since they may be what is broken. Only the text of an exception nobody handled is made in the ordinary way; if even that fails, `abort()` still leaves a reason.
2. `vrx-log` writes what is left in the queue, the loss summary, the driver details and then the reason: `crash: SIGSEGV, address 0x0, thread vrx-demod`.
3. The thread waits for this, but not longer than 0.2 s, or 0.4 s if someone is writing the reason just then or the file does not open at once. If there is no answer, it writes a short reason to the file itself, and if the files are being changed at that moment and none is open, it opens `vrx.log` first. That text does not go through the filter, so it has nothing personal in it. If the disk itself hangs, this write waits for it too: there is no way to limit it here.
4. The process ends the way the system does it, with its usual dump or report. The handler gives the system the same signal again if the failed instruction would not repeat by itself: otherwise the program would go on without a log.

Special cases:

- **`vrx-log` itself crashed.** It has nobody to wait for and writes the short reason. If another thread crashed at the same moment, `vrx-log` first lets it finish copying its reason: otherwise the process would end without any.
- **A line that was not finished** at that moment is skipped, the others are written.
- **A full stack.** The handler has a stack of its own, on Windows some room kept free on the usual one, in all threads of the core, in `gui` and in `render`.

## What can be lost

| What happened | What is missing |
|---|---|
| A crash | Nothing that was in the queue. Without an answer from `vrx-log`: the queue and the driver details, the short reason is there |
| The system killed the process | Lines not yet written: usually those of the last fraction of a millisecond, for urgent threads of the last 50 ms, or 150 ms if `control` is stuck. Also what `vrx-log` was still keeping in memory: the summary of losses, up to a minute of them while a source is open (their share is in `perf:`), the count of repeats of the last line, the driver details |
| More than 1024 lines came faster than the disk took them | The newest ones; the log says how many, and next to it is `log: slow disk` if the disk was the cause |
| The disk hangs until the end of the process | The lines since then, and there is nothing in the log about the disk either: the next start only says that the previous run did not finish |
| No space on the disk, or the next file cannot be opened | The lines until it works again. Then the log says how many: `log: 12 lines lost, the file did not take them` |
| Power failure | What the system had not yet put on the disk: the log does not ask for it |
| A full stack in a thread of a third-party library, Ubuntu and macOS | The reason and the lines not yet written. The next start says that the previous run did not finish |

## Rules for new code

```cpp
log::add("record: started, %u kb/s, %s", kbps, name);         // name: a C string
log::add("shot: cannot write: %s", log::Error{errno});        // "No space left on device (28)"
log::line("pipeline: " + text);                               // ready text: making it has already taken time
```

- **Lines are in English** and begin with the subject: `adapter:`, `record:`, `scan:`.
- **The format is a literal.** `vrx-log` reads it later, when a temporary string would no longer exist.
- **An urgent thread does not build strings** for the log. It gives numbers to `log::add()` and lets `vrx-log` make the text.
- **In `log.cpp`,** whatever only writes a line does not take the mutex: `vrx-log` holds it while it writes the file.
- **The thread that receives and processes does not report its own decisions.** It sets a flag in its counters, as `PipelineStats::weak_rests`, and `control` writes the line. So in the log it may come up to 200 ms later.
- **What the user is told goes through `Store.got()`,** short messages through `Store.say()`, which calls it. Both take a function, `() => qsTr("Screenshot saved")`, and not a ready text: for the log it is called once more with the dictionary silent, and then `qsTr()` gives the English text from the source.
- **A number that matters for how well the app runs** goes to the [metrics](metrics.md) and not into a line of its own.
- **What repeats and changes nothing** is counted, not written: a scan of auto search after which the picture is the same is only a number in `perf:`. The same goes for the scan card “Scanning channels”: it is the one message of the app that the log does not get.
- **A step that matters only when something fails** goes through `log::detail()`, and whoever sees the failure calls `log::details(true)`.
- **`flush()` where the process may end right after,** and only there. An end that no crash handler sees needs it most: `qFatal` on Windows ends the process this way.
