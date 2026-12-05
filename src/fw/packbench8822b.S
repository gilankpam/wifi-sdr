# SPDX-License-Identifier: GPL-2.0-only
# On-chip pack benchmark for the 8822B embedded CPU (MIPS16, little-endian), linked at 0x80000230.
#
# Question: can the CPU repack an LA bank fast enough to halve the USB cost? Each LA word is 8 bytes;
# its low 32 bits hold path A (I [11:0], Q [23:12], state [31:24]). Shipping only those (4 B/sample)
# halves the bytes per sample. The program gathers the low word of each 8-byte sample from src into
# a dense array at dst, reps times, and times each pass on REG 0x568 (us). The host fills src with a
# pattern (LA stopped) and checks dst afterwards.
#
# Variants (+0x0C):
#   0  read only, one sample per pass of the loop       3  gather, eight samples per pass
#   1  gather, one sample per pass                      4  read only, eight samples per pass
#   2  gather, four samples per pass                    5  write only (dst), eight per pass
#
# DMEM block at 0x80201000 (host-seeded fields marked *):
#   +0x00 magic 0x9ACB0001   +0x04 done (1)   +0x08 passes done   +0x20 t0 of the current pass
#  *+0x0C variant  *+0x10 reps (1..48)  *+0x14 src  *+0x18 dst  *+0x1C n (samples, multiple of 8)
#   +0x40 durations[reps] (us)
        .set    noreorder
        .set    mips16

        .macro  LI32 reg, val
        lui     \reg, (((\val) + 0x8000) >> 16) & 0xffff
        addiu   \reg, ((\val) & 0xffff) - (((\val) & 0x8000) << 1)
        .endm

        .text
        .globl  _start
_start:
        LI32    $16, 0x80201000         # s0 = DMEM state block
        lui     $17, 0xb864             # s1 = MAC registers (uncached)
        LI32    $2, 0x9acb0001
        sw      $2, 0($16)
        li      $2, 0
        sw      $2, 4($16)              # done = 0
        sw      $2, 8($16)              # passes = 0

rep:    lw      $4, 0x14($16)           # a0 = src
        lw      $5, 0x18($16)           # a1 = dst
        lw      $6, 0x1c($16)
        sll     $6, $6, 3
        addu    $6, $6, $4              # a2 = src end (8 B per sample)
        lw      $2, 0x0c($16)           # variant
        lw      $3, 0x568($17)
        sw      $3, 0x20($16)           # t0
        cmpi    $2, 1
        bteqz   v1
        cmpi    $2, 2
        bteqz   v2
        cmpi    $2, 3
        bteqz   v3
        cmpi    $2, 4
        bteqz   v4
        cmpi    $2, 5
        bteqz   v5

v0:     lw      $2, 0($4)
        addiu   $4, 8
        cmp     $4, $6
        btnez   v0
        b       fin
        nop

v1:     lw      $2, 0($4)
        sw      $2, 0($5)
        addiu   $4, 8
        addiu   $5, 4
        cmp     $4, $6
        btnez   v1
        b       fin
        nop

v2:     lw      $2, 0($4)
        lw      $3, 8($4)
        lw      $7, 16($4)
        lw      $17, 24($4)
        sw      $2, 0($5)
        sw      $3, 4($5)
        sw      $7, 8($5)
        sw      $17, 12($5)
        addiu   $4, 32
        addiu   $5, 16
        cmp     $4, $6
        btnez   v2
        b       fin
        nop

v3:     lw      $2, 0($4)
        lw      $3, 8($4)
        lw      $7, 16($4)
        lw      $17, 24($4)
        sw      $2, 0($5)
        sw      $3, 4($5)
        sw      $7, 8($5)
        sw      $17, 12($5)
        lw      $2, 32($4)
        lw      $3, 40($4)
        lw      $7, 48($4)
        lw      $17, 56($4)
        sw      $2, 16($5)
        sw      $3, 20($5)
        sw      $7, 24($5)
        sw      $17, 28($5)
        addiu   $4, 64
        addiu   $5, 32
        cmp     $4, $6
        btnez   v3
        b       fin
        nop

v4:     lw      $2, 0($4)
        lw      $3, 8($4)
        lw      $7, 16($4)
        lw      $2, 24($4)
        lw      $3, 32($4)
        lw      $7, 40($4)
        lw      $2, 48($4)
        lw      $3, 56($4)
        addiu   $4, 64
        cmp     $4, $6
        btnez   v4
        b       fin
        nop

v5:     sw      $2, 0($5)
        sw      $2, 4($5)
        sw      $2, 8($5)
        sw      $2, 12($5)
        sw      $2, 16($5)
        sw      $2, 20($5)
        sw      $2, 24($5)
        sw      $2, 28($5)
        addiu   $4, 64
        addiu   $5, 32
        cmp     $4, $6
        btnez   v5

fin:    lui     $17, 0xb864             # v2/v3 used s1 as data
        lw      $3, 0x568($17)
        lw      $2, 0x20($16)
        subu    $3, $3, $2              # duration
        lw      $2, 8($16)              # i
        sll     $7, $2, 2
        addu    $7, $7, $16
        sw      $3, 0x40($7)            # durations[i]
        addiu   $2, 1
        sw      $2, 8($16)
        lw      $3, 0x10($16)
        cmp     $2, $3
        btnez   rep
        li      $2, 1
        sw      $2, 4($16)              # done
hang:   b       hang
        nop
