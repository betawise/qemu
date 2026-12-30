/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Avoid libc startup code that requires a 68020. */
#include <asm/unistd.h>

    .data
    .balign 4
buffer:
    .space  8
action:
    .long   handler, 0x40000004, 0, 0, 0 /* SA_NODEFER | SA_SIGINFO */
checked_store:
    .byte   0

    .text
    .globl _start
_start:
    lea     buffer+1, %a0
    move.b  #1, (%a0)
    move.l  #0x12345678, 1(%a0)    /* Even, not four-byte aligned */
    cmpi.b  #1, (%a0)
    bne.s   fail
    cmpi.l  #0x12345678, 1(%a0)
    bne.s   fail

    move.l  #__NR_rt_sigaction, %d0
    moveq   #7, %d1                 /* SIGBUS */
    move.l  #action, %d2
    moveq   #0, %d3
    moveq   #8, %d4
    trap    #0
    tst.l   %d0
    bne.s   fail
    lea     buffer+1, %a0
    move.l  #0xabcdef01, %d0
    move.l  %d0, (%a0)
fail:
    moveq   #1, %d1
    bra.s   exit
handler:
    move.l  8(%sp), %a0             /* siginfo_t */
    cmpi.l  #1, 8(%a0)              /* si_code == BUS_ADRALN */
    bne.s   fail
    tst.b   checked_store
    bne.s   check_fetch
    cmpi.l  #buffer+1, 12(%a0)      /* si_addr */
    bne.s   fail
    cmpi.b  #1, buffer+1            /* No partial write */
    bne.s   fail
    cmpi.l  #0x12345678, buffer+2
    bne.s   fail
    move.b  #1, checked_store
    lea     fail+1, %a0
    jmp     (%a0)
check_fetch:
    cmpi.l  #fail+1, 12(%a0)
    bne.s   fail
    moveq   #0, %d1
exit:
    moveq   #__NR_exit, %d0
    trap    #0
