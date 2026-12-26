# SPDX-License-Identifier: GPL-2.0-only
# LA capture streamer for the 8822B embedded CPU (MIPS16, little-endian), linked at 0x80000230.
#
# The LA ring (TXFF 0x20000..0x40000, 8 B/sample) is two 64 KiB banks. Each bank is shipped while the
# ADC fills the other one, as five C2H packets on bulk-IN EP 0x84:
#   data k = 0..3   bank bytes [128 + k*16352, +16352); the 24-byte RX descriptor is written in place
#                   just before the payload, over data that has already been shipped or saved
#   trailer         RX SRAM 0x1000: descriptor (host-staged), bank bytes [0, 128), stamps
# The last sample of a shipped bank is then overwritten with the sentinel 0xA5A5A5A5_5E47F1E1. If the
# host sees it in the next revolution, the bank was shipped before the ADC had filled it.
#
# Timing is open-loop on REG 0x568 (us), in units of 1/5 us (names ending in 5), so that bank periods
# are integers at every rate: period5 = 512 << rate.
# Measured: capture starts at TXFF 0x20000 within ~1 us of arming; no ADC drift against REG 0x568 over 5 s.
#
# Continuous mode: arm once, then ship the banks in turn.
# Gapped mode (rates the link cannot sustain): arm, wait for bank 0, stop the LA, ship bank 0, repeat.
# The host stops the program by halting the CPU and does not access registers while streaming.
#
# State block, DMEM 0x80201000 (* = seeded by the host):
#    +0x00  magic 0x57535431 ("WST1")
#    +0x04  seq: number of the current bank
#    +0x08  state (1 = running)
#    +0x0C  target5: when the current bank is due
#    +0x10  t_arm (us)
#   *+0x14  1 = arm the LA, 0 = synthetic data
#   *+0x18  period5
#   *+0x1C  guard5
#   *+0x20  data descriptor word 0
#   *+0x24  1 = gapped, 0 = continuous
#   *+0x28  C2H request timeout before an RX DMA pulse (us, 0 = none)
#    +0x2C  when the pending C2H request was written (us)
#   *+0x30  RX DMA pulse count (seeded 0)
#   *+0x34  skip a bank that is later than this (1/5 us, 0 = never; must be 0 in gapped mode)
#   *+0x38  skipped bank count
#   *+0x100, +0x140  bank 0 / 1 records: +0 bank CPU address, +4 + 8k {descriptor CPU address, request}
#
# Trailer stamps, CPU 0xb8701098:
#   +0 seq, +4 target5, +8 start5, +12 end5, +16 RX DMA pulse count,
#   +20..+32 when each data packet was taken (1/5 us), +36 skipped bank count
        .set    noreorder
        .set    mips16

        .macro  LI32 reg, val
        lui     \reg, (((\val) + 0x8000) >> 16) & 0xffff
        addiu   \reg, ((\val) & 0xffff) - (((\val) & 0x8000) << 1)
        .endm

        # v0 = 5 * REG 0x568 (clobbers v1)
        .macro  NOW5
        lw      $3, 0x568($17)
        sll     $2, $3, 2
        addu    $2, $2, $3
        .endm

        # Write the C2H request in v0 and wait until the engine takes it (clobbers v0, v1).
        # The engine can hang with 0x294 BIT16 set. If the request is still pending after the +0x28
        # timeout, toggle the RX DMA enables in REG_CR to restart it, then wait again.
        # A 16 KiB packet normally takes 38..49 us.
        .macro  SEND
        sw      $2, 0x294($17)
        lw      $3, 0x568($17)
        sw      $3, 0x2c($16)           # request time
99:     lw      $2, 0x294($17)
        lui     $3, 1
        and     $2, $3
        beqz    $2, 97f                 # taken
        lw      $3, 0x28($16)
        beqz    $3, 99b                 # no timeout
        lw      $2, 0x568($17)
        lw      $3, 0x2c($16)
        subu    $2, $2, $3              # us waited
        lw      $3, 0x28($16)
        sltu    $2, $3
        btnez   99b                     # not timed out yet
        lbu     $2, 0x100($17)
        li      $3, 0xf5
        and     $3, $2
        sb      $3, 0x100($17)          # HCI_RXDMA_EN (bit 1) and RXDMA_EN (bit 3) off
        li      $3, 40
98:     addiu   $3, -1
        bnez    $3, 98b                 # ~10 us
        sb      $2, 0x100($17)          # back on
        lw      $2, 0x30($16)
        addiu   $2, 1
        sw      $2, 0x30($16)           # pulse count++
        lw      $3, 0x568($17)
        sw      $3, 0x2c($16)           # restart the timeout
        b       99b
97:
        .endm

        .text
        .globl  _start
_start:
        LI32    $16, 0x80201000         # s0 = state block
        lui     $17, 0xb864             # s1 = MAC registers (uncached)
        LI32    $7, 0x80201100          # a3 = bank 0 record
        LI32    $2, 0x57535431
        sw      $2, 0($16)              # magic
        li      $2, 0
        sw      $2, 4($16)              # seq = 0
        li      $2, 1
        sw      $2, 8($16)              # running
        lw      $2, 0x14($16)
        beqz    $2, 1f                  # synthetic: leave the LA stopped
        li      $3, 0xcb
        sb      $3, 0x7c0($17)          # arm: capture starts at bank 0
1:      lw      $3, 0x568($17)
        sw      $3, 0x10($16)           # t_arm
        sll     $2, $3, 2
        addu    $2, $2, $3
        lw      $4, 0x18($16)
        addu    $2, $2, $4
        lw      $4, 0x1c($16)
        addu    $2, $2, $4
        sw      $2, 0x0c($16)           # target5 = 5 * t_arm + period5 + guard5

bank:   lw      $3, 0x24($16)
        beqz    $3, 5f
        li      $3, 0xcb
        sb      $3, 0x7c0($17)          # gapped: re-arm, capture restarts at bank 0
        NOW5
        lw      $4, 0x18($16)
        addu    $2, $2, $4
        lw      $4, 0x1c($16)
        addu    $2, $2, $4
        sw      $2, 0x0c($16)           # target5 = now5 + period5 + guard5
5:      lw      $5, 0x0c($16)           # a1 = target5
        # Skip banks that are too late to be shipped before the ADC overwrites them.
        lw      $3, 0x34($16)
        beqz    $3, 2f
        NOW5
        subu    $2, $2, $5              # lateness (signed)
        lw      $3, 0x34($16)
        slt     $3, $2                  # T = limit < lateness
        bteqz   2f
        lw      $2, 0x18($16)
        addu    $5, $5, $2
        sw      $5, 0x0c($16)           # target5 += period5
        lw      $2, 4($16)
        addiu   $2, 1
        sw      $2, 4($16)              # seq++
        lw      $2, 0x38($16)
        addiu   $2, 1
        sw      $2, 0x38($16)           # skipped++
        li      $2, 0x40
        xor     $7, $2                  # other bank record
        b       5b
2:      NOW5
        subu    $2, $2, $5
        slti    $2, 0                   # T = now5 < target5
        btnez   2b
        addu    $4, $2, $5              # a0 = start5
        lw      $3, 0x24($16)
        beqz    $3, 6f
        li      $3, 0
        sb      $3, 0x7c0($17)          # gapped: stop the LA
6:
        LI32    $6, 0xb8701098          # a2 = trailer stamps
        lw      $2, 4($16)
        sw      $2, 0($6)               # seq
        sw      $5, 4($6)               # target5
        sw      $4, 8($6)               # start5

        # Save bank bytes [0, 128) to the trailer: descriptor 0 will overwrite [104, 128).
        lw      $4, 0($7)               # a0 = bank CPU address
        LI32    $6, 0xb8701018          # a2 = trailer payload
        li      $5, 32
3:      lw      $2, 0($4)
        sw      $2, 0($6)
        addiu   $4, 4
        addiu   $6, 4
        addiu   $5, -1
        bnez    $5, 3b

        move    $4, $7
        addiu   $4, 4                   # a0 = &record.chunk[0]
        li      $5, 4                   # a1 = packets left
4:      lw      $6, 0($4)               # a2 = descriptor CPU address
        lw      $2, 0x20($16)
        sw      $2, 0($6)               # length | OWN
        li      $2, 0
        sw      $2, 4($6)
        sw      $2, 12($6)
        sw      $2, 16($6)
        sw      $2, 20($6)
        lui     $2, 0x1000
        sw      $2, 8($6)               # byte 11 = 0x10: C2H
        lw      $2, 4($4)
        SEND
        NOW5                            # when this packet was taken
        sll     $6, $5, 2               # a2 = 4 * packets left
        LI32    $3, 0xb87010bc          # trailer stamps + 36
        subu    $3, $3, $6
        sw      $2, 0($3)               # stamps + 20 + 4k
        addiu   $4, 8
        addiu   $5, -1
        bnez    $5, 4b

        NOW5
        LI32    $6, 0xb8701098
        sw      $2, 12($6)              # end5
        lw      $2, 0x30($16)
        sw      $2, 16($6)              # RX DMA pulse count
        lw      $2, 0x38($16)
        sw      $2, 36($6)              # skipped bank count
        lw      $6, 0($7)
        LI32    $2, 0xfff8
        addu    $6, $6, $2              # a2 = last sample of the bank
        LI32    $2, 0x5e47f1e1
        sw      $2, 0($6)               # sentinel
        LI32    $2, 0xa5a5a5a5
        sw      $2, 4($6)
        LI32    $2, 0x00011000          # trailer request: RX SRAM 0x1000
        SEND

        lw      $2, 4($16)
        addiu   $2, 1
        sw      $2, 4($16)              # seq++
        lw      $2, 0x0c($16)
        lw      $3, 0x18($16)
        addu    $2, $2, $3
        sw      $2, 0x0c($16)           # target5 += period5
        lw      $2, 0x24($16)
        bnez    $2, bank                # gapped: always bank 0
        li      $2, 0x40
        xor     $7, $2                  # other bank record
        b       bank
        nop
