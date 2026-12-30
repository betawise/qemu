/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef ALPHASMART_BRIDGE_H
#define ALPHASMART_BRIDGE_H

#include <stdint.h>
#include <stdbool.h>

typedef enum AlphaMode {
    ALPHA_COPY,
    ALPHA_SHARED,
    ALPHA_BLOCK,
    ALPHA_INLINE,
    ALPHA_EVENT,
    ALPHA_DIRECT,
} AlphaMode;

extern AlphaMode alpha_mode;
bool alpha_advance(unsigned cycles, unsigned level, unsigned vector);
int alpha_tests(void);
uint64_t alpha_read(uint32_t addr, unsigned size);
void alpha_write(uint32_t addr, unsigned size, uint64_t value);
uint8_t *alpha_reset(const uint8_t *ram, unsigned ram_size,
                     const uint8_t *flash, unsigned flash_size);
enum { ALPHA_A7 = 15, ALPHA_PC, ALPHA_SR };
/* Low bits encode the transfer size in bytes. */
enum { ALPHA_SIZE = 7, ALPHA_STORE = 8 };
enum { ALPHA_READ = 1, ALPHA_WRITE = 2, ALPHA_WATCH = 4 };
extern unsigned alpha_hooks;
uint32_t alpha_register(unsigned reg, bool write, uint32_t value);
void alpha_invalidate(uint32_t address, unsigned bytes);
void alpha_flush(void);
void alpha_request_exit(void);
bool alpha_has_point(uint32_t pc);
bool alpha_visit(uint32_t pc);
uint32_t alpha_bus(uint32_t pc, uint32_t addr, uint32_t value, unsigned op);
bool alpha_interrupted(void);
void alpha_copy_ram(uint8_t *ram);
unsigned alpha_execute(unsigned level, unsigned vector, unsigned budget);
bool alpha_halted(void);
void alpha_changed(const uint8_t *image, unsigned offset, unsigned length);
void alpha_flash_mode(bool direct);

#endif
