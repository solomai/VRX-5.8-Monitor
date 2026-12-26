# stream8822b: streaming samples

A program for the embedded processor of the RTL8822B (MIPS16, little-endian). It continuously sends over USB the ADC samples that the chip's logic analyzer (LA) writes to a ring buffer. Why it is needed: [constraints](../constraints.md#chip-and-adapter).

| | |
|---|---|
| Code | [stream8822b.S](../../firmware/stream8822b.S), GPL-2.0-only |
| Binary | [stream8822b.bin](../../firmware/stream8822b.bin), 512 bytes |
| Addresses | 0x80000230–0x8000042F, entry point `_start` = 0x80000230 |
| Output | bulk-IN EP 0x84, 5 C2H (chip to host) packets per bank |

The program uses no stack, interrupts or function calls. It never exits: the host stops the processor. While the stream is running, the host does not access the chip's registers.

## Principle

The LA ring (the TXFF buffer, 0x20000–0x3FFFF) is divided into two banks of 64 KiB, that is 8192 samples each. While the ADC fills one bank, the program sends the other.

A bank goes out as five packets: four with data and a trailer. The data of every packet must be preceded by a 24-byte descriptor. To avoid copying 64 KiB, the program writes the descriptors straight into the ring, over bytes that have already been sent. Before the first packet there are no such bytes yet, so it first copies the beginning of the bank to the trailer.

The program determines that a bank is ready only by the timer, without a signal from the LA.

| Mode | When | How it works |
|---|---|---|
| Continuous (`+0x24` = 0) | USB keeps up with the ADC | The LA is started once, banks 0 and 1 are sent in turn |
| With pauses, gapped (`+0x24` = 1) | USB does not keep up | Start the LA → fill bank 0 → stop the LA → send bank 0 → repeat |

## Structure

![Program blocks and their dependencies](stream8822b-blocks.svg)

| Block | Lines | Address | What it does |
|---|---|---|---|
| 1. Initialization, `_start` | [95–117](../../firmware/stream8822b.S#L95-L117) | 0x80000230 | Writes `magic`, `seq` = 0, `state` = 1. Starts the LA if `+0x14` ≠ 0. Computes the first `target5` |
| 2. LA restart, `bank` | [119–128](../../firmware/stream8822b.S#L119-L128) | 0x80000274 | Gapped only: starts the LA from bank 0, computes `target5` from the current time |
| 3. Skip, `5:` | [129–149](../../firmware/stream8822b.S#L129-L149) | 0x80000290 | If the lateness is greater than `+0x34`, moves to the next bank: `seq` + 1, `skipped` + 1, `target5` + `period5`. Repeats until the lateness fits the limit |
| 4. Wait, `2:` | [150–158](../../firmware/stream8822b.S#L150-L158) | 0x800002BE | Waits for `target5`. In gapped mode stops the LA |
| 5. Bank start, `6:` | [159–175](../../firmware/stream8822b.S#L159-L175) | 0x800002D8 | Writes `seq`, `target5`, `start5` and bank bytes 0–127 to the trailer |
| 6. Data packets, `4:` | [177–199](../../firmware/stream8822b.S#L177-L199) | 0x80000300 | Four times: descriptor → request (`SEND`) → timestamp |
| 7. Bank end | [201–216](../../firmware/stream8822b.S#L201-L216) | 0x80000386 | Writes `end5` and the counters, puts a marker into the last sample of the bank, sends the trailer (`SEND`) |
| 8. Next bank | [218–230](../../firmware/stream8822b.S#L218-L230) | 0x80000412 | `seq` + 1, `target5` + `period5`. In continuous mode switches the bank. Returns to block 2 |

### Macros

| Macro | Lines | Purpose |
|---|---|---|
| `LI32` | [44–47](../../firmware/stream8822b.S#L44-L47) | Loads a 32-bit constant (`lui` + `addiu`) |
| `NOW5` | [50–54](../../firmware/stream8822b.S#L50-L54) | `v0` = 5 × timer 0x568; changes `v1` |
| `SEND` | [60–91](../../firmware/stream8822b.S#L60-L91) | Sends a packet; changes `v0`, `v1`. Inlined twice: in blocks 6 and 7 |

`SEND` writes the request to 0x294 and waits for the hardware to clear BIT16. If this does not happen within `+0x28` µs, it considers the RX DMA hung: it clears bits 1 and 3 in `REG_CR` for ~10 µs, restores them, increments the pulse counter and waits on. The number of attempts is not limited.

### Processor registers

| Register | Contents |
|---|---|
| `s0` ($16) | State block, 0x80201000 |
| `s1` ($17) | MAC registers, 0xB8640000 (uncached) |
| `a3` ($7) | Record of the current bank |
| `a0`–`a2` ($4–$6) | Addresses and counters inside the blocks |
| `v0`, `v1` ($2, $3) | Intermediate values |

## Data

### State block, 0x80201000

The “host” fields have to be written before the start. Times with the suffix `5` are measured in 1/5 µs.

| Offset | Field | Written by | Contents |
|---|---|---|---|
| +0x00 | `magic` | program | 0x57535431 (“WST1”) |
| +0x04 | `seq` | program | Number of the current bank |
| +0x08 | `state` | program | 1 after the start, does not change afterwards |
| +0x0C | `target5` | program | When the bank should be ready |
| +0x10 | `t_arm` | program | LA start time, µs |
| +0x14 | | host | 1: start the LA, 0: synthetic data |
| +0x18 | `period5` | host | Bank duration |
| +0x1C | `guard5` | host | Margin after the bank is filled |
| +0x20 | | host | Word 0 of the data descriptor: length and OWN |
| +0x24 | | host | 1: gapped, 0: continuous |
| +0x28 | | host | Request timeout before an RX DMA pulse, µs; 0: no pulses |
| +0x2C | | program | When the current request was written, µs |
| +0x30 | | both | Number of RX DMA pulses; the host writes 0 |
| +0x34 | | host | Allowed bank lateness, 1/5 µs; 0: do not skip |
| +0x38 | `skipped` | both | Number of skipped banks; the host sets the initial value |
| +0x100, +0x140 | | host | Records of banks 0 and 1 |

**A bank record**, 36 bytes: +0 the bank address for the processor; then for each packet k = 0…3: +4 + 8k the descriptor address, +8 + 8k the value for register 0x294.

### Bank layout

| Packet | Data, bank bytes | Descriptor, bank bytes | What was in the descriptor's place |
|---|---|---|---|
| 0 | 128–16479 | 104–127 | Copied to the trailer |
| 1 | 16480–32831 | 16456–16479 | End of packet 0 |
| 2 | 32832–49183 | 32808–32831 | End of packet 1 |
| 3 | 49184–65535 | 49160–49183 | End of packet 2 |

The data descriptor: word 0 from `+0x20`, word 2 = 0x10000000 (the C2H flag), the rest are zeros.

### Trailer, RX SRAM 0x1000 (0xB8701000 for the processor)

| Offset | Size | Contents |
|---|---|---|
| +0x00 | 24 | Descriptor, prepared by the host |
| +0x18 | 128 | Bank bytes 0–127 |
| +0x98 | 4 | `seq` |
| +0x9C | 4 | `target5` |
| +0xA0 | 4 | `start5`: start of sending |
| +0xA4 | 4 | `end5`: the four data packets have been taken |
| +0xA8 | 4 | Number of RX DMA pulses |
| +0xAC | 16 | When each of the four packets was taken, 1/5 µs |
| +0xBC | 4 | Number of skipped banks |

The host restores a bank like this: bytes 0–127 from the trailer, then the data of packets 0–3 in a row.

### MAC registers, 0xB8640000 +

| Register | Access | Purpose |
|---|---|---|
| 0x100 `REG_CR` | byte, R/W | Bit 1 `HCI_RXDMA_EN`, bit 3 `RXDMA_EN` |
| 0x294 | word, R/W | C2H request; BIT16 = 1 until the packet is taken. 0x00011000 for the trailer |
| 0x568 | word, R | Timer, µs |
| 0x7C0 | byte, W | 0xCB starts the LA from the beginning of bank 0, 0x00 stops it |

## Timing

`period5 = 512 << rate`. The 1/5 µs unit is needed so that the bank period is an integer at every rate and no error accumulates. The rate and stream in the table are computed from the bank size.

| rate | MS/s | `period5` | Bank period, µs | Sample stream, MB/s |
|---|---|---|---|---|
| 0 | 80 | 512 | 102.4 | 640 |
| 1 | 40 | 1024 | 204.8 | 320 |
| 2 | 20 | 2048 | 409.6 | 160 |
| 3 | 10 | 4096 | 819.2 | 80 |
| 4 | 5 | 8192 | 1638.4 | 40 |

- **Deadline of the first bank:** `target5` = 5 × `t_arm` + `period5` + `guard5`. After that, continuous mode adds `period5`, regardless of the actual sending time.
- **The margin at 40 MS/s is small.** A 16 KiB packet is usually taken in 38–49 µs, four in 152–196 µs out of 204.8. At 80 MS/s they do not fit the period, so gapped is needed there.
- **Lateness limit:** the ADC starts overwriting the bank `period5` − `guard5` after `target5`. Choose `+0x34` with this in mind.
- **Overflow:** time in 1/5 µs wraps to zero every ~14.3 min (2³² / 5 µs). The program compares a signed difference, so it keeps working. The host has to account for this in the timestamps.

According to a comment in the code, the capture starts from 0x20000 within ~1 µs after the LA starts, and no drift between the ADC and the timer was found over 5 s.

## How the host detects failures

| Sign | What it means |
|---|---|
| The last sample of the bank = 0xA5A5A5A5_5E47F1E1 | The bank was sent before the ADC filled it: the marker is left from the previous revolution. A larger `guard5` is needed |
| A gap in `seq`, `skipped` grows | The program skipped banks because of lateness |
| `start5` is noticeably greater than `target5` | Sending falls behind; the data may already have been overwritten |
| The pulse counter grows | The RX DMA hung and was restarted. A pulse during the sending of the trailer is visible only in the next trailer |

## Limitations

- **In gapped mode `+0x34` must be 0.** A skip switches to bank 1 and does not restart the LA.
- **Synthetic data is suitable only for continuous mode.** In gapped mode block 2 starts the LA regardless of `+0x14`.
- **Synthetic data is corrupted from the second revolution on.** The ADC does not refresh the ring, so four descriptors and a marker remain in every bank, 104 bytes in total. The marker check always triggers in this mode.
- **With `+0x28` = 0 an RX DMA hang stops the program forever:** `SEND` waits without a time limit.
- **With `+0x34` = 0 a lag is not reset.** The program sends banks without waiting until it catches up with the schedule.
- **Clearing BIT16 is treated as the end of reading the packet.** Right after it the program writes the next descriptor over the end of that packet.
- **In continuous mode the program does not stop the LA.** The host has to do it after stopping the processor.

## Building

```sh
mkdir -p .build/firmware
mipsel-linux-gnu-as -EL -mips32r2 -mmips16e2 -mabi=32 -o .build/firmware/stream8822b.o firmware/stream8822b.S
mipsel-linux-gnu-ld -EL -Ttext=0x80000230 -e _start -o .build/firmware/stream8822b.elf .build/firmware/stream8822b.o
mipsel-linux-gnu-objcopy -O binary -j .text .build/firmware/stream8822b.elf .build/firmware/stream8822b.bin
```

The `-mmips16e2` flag is mandatory: base MIPS16 has no `lui` instruction. With binutils 2.42 the result matches `firmware/stream8822b.bin` byte for byte.
