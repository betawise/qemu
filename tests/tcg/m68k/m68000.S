/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <asm/unistd.h>

    .text
    .globl _start
_start:
    move.l  %sp, %a0
    move.w  #0x4000, -(%sp)
    asl.w   (%sp)
    bvc     fail
    lsr.w   (%sp)
    cmpi.w  #0x4000, (%sp)+
    bne     fail

    /* A byte operation still moves the stack pointer by two. */
    clr.w   -(%sp)
    tas     (%sp)+
    cmpa.l  %a0, %sp
    bne     fail
    move.w  #0x0100, -(%sp)
    move.w  #0x0200, -(%sp)
    move.l  %sp, %a1
    move.l  %a0, %sp
    move.w  #0, %ccr
    addx.b  -(%sp), -(%sp)
    cmpa.l  %a1, %sp
    bne     fail
    cmpi.b  #3, (%sp)
    bne     fail
    move.l  %a0, %sp

    /* ABCD carries the unadjusted 0x7a across the sign boundary. */
    moveq   #0x39, %d0
    moveq   #0x41, %d1
    move.w  #4, %ccr
    abcd    %d0, %d1
    bvc     fail
    bpl     fail
    cmpi.b  #0x80, %d1
    bne     fail

    move.l  #0x80000000, %d0
    divs.w  #-1, %d0
    bvc     fail
    bpl     fail
    cmpi.l  #0x80000000, %d0
    bne     fail

    /* Ignore the unused high byte of a static bit number. */
    moveq   #0, %d0
    .word   0x08c0, 0xff01
    cmpi.l  #2, %d0
    bne     fail
    moveq   #0, %d1
    bra.s   exit
fail:
    moveq   #1, %d1
exit:
    moveq   #__NR_exit, %d0
    trap    #0
