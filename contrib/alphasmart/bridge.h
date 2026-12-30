/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ALPHASMART_BRIDGE_H
#define ALPHASMART_BRIDGE_H

#include <stdint.h>
#include <stdbool.h>

int alpha_tests(void);
uint64_t alpha_read(uint32_t addr, unsigned size);
void alpha_write(uint32_t addr, unsigned size, uint64_t value);
void alpha_reset(const uint8_t *ram, const uint8_t *flash);
void alpha_copy_ram(uint8_t *ram);
unsigned alpha_execute(unsigned level, unsigned vector, unsigned budget);
bool alpha_halted(void);
void alpha_flash_mode(bool direct, const uint8_t *flash);

#endif
