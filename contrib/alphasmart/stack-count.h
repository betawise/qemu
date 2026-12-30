/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ALPHASMART_STACK_COUNT_H
#define ALPHASMART_STACK_COUNT_H

#include <stdint.h>

typedef struct CPUState CPUState;

/* GNU ld provides the real symbol when linking with --wrap. */
void __real_tb_invalidate_phys_range_fast(CPUState *cpu, uint64_t start,
                                          unsigned len, uintptr_t ra);
void __wrap_tb_invalidate_phys_range_fast(CPUState *cpu, uint64_t start,
                                          unsigned len, uintptr_t ra);

#endif
