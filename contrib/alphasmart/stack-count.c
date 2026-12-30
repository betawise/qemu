/*
 * Linux linker probe for the private machine. RAM is the first RAMBlock.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>

#include "stack-count.h"

static uint64_t checks[0x80000 / 4096];

void __wrap_tb_invalidate_phys_range_fast(CPUState *cpu, uint64_t start,
                                          unsigned len, uintptr_t ra)
{
    if (start < 0x80000) {
        checks[start / 4096]++;
    }
    __real_tb_invalidate_phys_range_fast(cpu, start, len, ra);
}

static void __attribute__((destructor)) report_checks(void)
{
    unsigned i;

    for (i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
        if (checks[i]) {
            fprintf(stderr, "dirty %x %" PRIu64 "\n", i, checks[i]);
        }
    }
}
