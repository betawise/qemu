/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * On the 68000 and 68010, 0xff is a byte displacement of -1.
 * Keep the branch untaken: its target would be odd.  If the decoder
 * consumes a long displacement, it skips the moveq and exits with 1.
 */
    .text
    .globl _start
_start:
    moveq   #1, %d1
    .word   0x67ff              /* beq.s .+1 */
    moveq   #0, %d1
    nop
    moveq   #1, %d0             /* exit */
    trap    #0
