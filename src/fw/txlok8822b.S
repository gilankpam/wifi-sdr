# SPDX-License-Identifier: GPL-2.0-only
# LSSI table player for the 8822B embedded CPU: plays a table of 32-bit words
# into one BB register (an RF path's LSSI port, 0x0c90 / 0x0e90) round-robin,
# flat out or with a spin delay between words. Used to rotate the LO-leak IDAC
# (RF 0x58) and to measure the real RF write rate. Linked at 0x80000230 behind
# the vendor prologue.
#
# DMEM block at 0x80201000 (host-seeded):
#   +0  magic 0x54584C31 ("TXL1")   +4  BB register offset (0x0000..0xffff)
#   +8  write count                 +12 index mask in bytes ((N-1)*4, N a power of 2)
#   +16 spin count per word         +20 t0 (scratch)
#   +24 elapsed microseconds        +28 done (1)
#   +0x40 table of N words
        .set    noreorder
        .set    mips16

        .macro  LI32 reg, val
        lui     \reg, (((\val) + 0x8000) >> 16) & 0xffff
        addiu   \reg, ((\val) & 0xffff) - (((\val) & 0x8000) << 1)
        .endm

        .text
        .globl  _start
_start:
        LI32    $16, 0x80201000         # s0 = DMEM block
        lui     $3, 0xb864              # MAC/BB base (uncached)
        lw      $4, 4($16)
        addu    $17, $3, $4             # s1 = register address
        addiu   $4, $16, 0x40           # a0 = table
        lw      $5, 12($16)             # a1 = index mask (bytes)
        lw      $6, 8($16)              # a2 = count
        li      $7, 0                   # a3 = index (bytes)
        lw      $2, 0x568($3)
        sw      $2, 20($16)             # t0
1:      addu    $3, $4, $7
        lw      $2, 0($3)
        sw      $2, 0($17)
        lw      $2, 16($16)             # spin
2:      beqz    $2, 3f
        nop
        addiu   $2, -1
        b       2b
        nop
3:      addiu   $7, 4
        and     $7, $5
        addiu   $6, -1
        bnez    $6, 1b
        nop
        lui     $3, 0xb864
        lw      $2, 0x568($3)
        lw      $3, 20($16)
        subu    $2, $2, $3
        sw      $2, 24($16)             # elapsed us
        li      $2, 1
        sw      $2, 28($16)             # done
4:      b       4b
        nop
