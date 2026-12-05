# SPDX-License-Identifier: GPL-2.0-only
# Ship-and-pack benchmark for the 8822B embedded CPU (MIPS16, little-endian), linked at 0x80000230.
#
# Questions (notes/usb2-bandwidth-ideas.md): does a CPU gather slow down while a C2H packet is in
# flight (and the packet while the CPU gathers)? What does a bank cost when part of it is packed to
# 4 B/sample on the chip while the rest ships raw?
#
# Per rep: t0, then for each step k: issue request k (0 = none), gather gn[k] samples (the low 32
# bits of each 8-byte word; src and dst run on from step to step), stamp tg, wait for the request,
# stamp tp. After the last step: ttot.
#
# DMEM block at 0x80201000 (host-seeded fields marked *):
#   +0x00 magic 0x5B1B0002   +0x04 done (1)   +0x08 reps done   +0x24 t0 of the current rep   +0x28 k
#   +0x2C max ttot  +0x30 sum ttot  *+0x34 limit (us)  +0x38 reps with ttot > limit
#  *+0x10 reps  *+0x14 steps (1..8)  *+0x18 src  *+0x1C dst
#   +0x40 steps [8] x {*request, *gn (multiple of 8), tg, tp} (us from t0, last rep)
#   +0x100 ttot [rep & 15] (us)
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
        LI32    $2, 0x5b1b0002
        sw      $2, 0($16)
        li      $2, 0
        sw      $2, 4($16)              # done = 0
        sw      $2, 8($16)              # reps done = 0
        sw      $2, 0x2c($16)           # max ttot
        sw      $2, 0x30($16)           # sum ttot
        sw      $2, 0x38($16)           # reps over the limit

rep:    lw      $3, 0x568($17)
        sw      $3, 0x24($16)           # t0
        lw      $4, 0x18($16)           # a0 = src
        lw      $5, 0x1c($16)           # a1 = dst
        move    $7, $16
        addiu   $7, 0x40                # a3 = step record
        li      $2, 0
        sw      $2, 0x28($16)           # k = 0
step:   lw      $2, 0($7)
        beqz    $2, g
        sw      $2, 0x294($17)          # issue the request
g:      lw      $6, 4($7)               # gn
        beqz    $6, gdone
        sll     $6, $6, 3
        addu    $6, $6, $4              # a2 = src end
gl:     lw      $2, 0($4)
        lw      $3, 8($4)
        sw      $2, 0($5)
        sw      $3, 4($5)
        lw      $2, 16($4)
        lw      $3, 24($4)
        sw      $2, 8($5)
        sw      $3, 12($5)
        lw      $2, 32($4)
        lw      $3, 40($4)
        sw      $2, 16($5)
        sw      $3, 20($5)
        lw      $2, 48($4)
        lw      $3, 56($4)
        sw      $2, 24($5)
        sw      $3, 28($5)
        addiu   $4, 64
        addiu   $5, 32
        cmp     $4, $6
        btnez   gl
gdone:  lw      $3, 0x568($17)
        lw      $2, 0x24($16)
        subu    $3, $3, $2
        sw      $3, 8($7)               # tg
        lw      $2, 0($7)
        beqz    $2, nw
w:      lw      $2, 0x294($17)
        lui     $3, 1
        and     $2, $3
        bnez    $2, w
nw:     lw      $3, 0x568($17)
        lw      $2, 0x24($16)
        subu    $3, $3, $2
        sw      $3, 12($7)              # tp
        addiu   $7, 16
        lw      $2, 0x28($16)
        addiu   $2, 1
        sw      $2, 0x28($16)
        lw      $3, 0x14($16)
        cmp     $2, $3
        btnez   step

        lw      $3, 0x568($17)
        lw      $2, 0x24($16)
        subu    $3, $3, $2
        lw      $2, 0x30($16)
        addu    $2, $2, $3
        sw      $2, 0x30($16)           # sum += ttot
        lw      $2, 0x2c($16)
        sltu    $2, $3                  # T = max < ttot
        bteqz   1f
        sw      $3, 0x2c($16)           # max = ttot
1:      lw      $2, 0x34($16)
        sltu    $2, $3                  # T = limit < ttot
        bteqz   1f
        lw      $2, 0x38($16)
        addiu   $2, 1
        sw      $2, 0x38($16)           # over++
1:      lw      $2, 8($16)
        li      $6, 15
        and     $6, $2
        sll     $6, $6, 2
        addu    $6, $6, $16
        sw      $3, 0x100($6)           # ttot[rep & 15]
        addiu   $2, 1
        sw      $2, 8($16)
        lw      $3, 0x10($16)
        cmp     $2, $3
        btnez   rep
        li      $2, 1
        sw      $2, 4($16)              # done
hang:   b       hang
        nop
