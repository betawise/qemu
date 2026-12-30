/*
 * Headless AlphaSmart benchmark machine, one CPU and one active board.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/main-loop.h"
#include "qapi/error.h"
#include "hw/core/boards.h"
#include "target/m68k/cpu.h"
#include "system/runstate.h"
#include "system/memory.h"
#include "system/address-spaces.h"
#include "exec/icount.h"
#include "exec/helper-proto.h"
#include "exec/translation-block.h"
#include "accel/tcg/cpu-loop.h"
#include "exec/cputlb.h"
#include "exec/page-protection.h"
#include "exec/target_page.h"
#include "accel/tcg/cpu-ops.h"
#include "exec/tb-flush.h"
#include "accel/tcg/tcg-accel-ops.h"
#include "accel/tcg/tcg-accel-ops-icount.h"
#include "contrib/alphasmart/bridge.h"

#define FLASH_BASE 0x400000
#define FLASH_DATA (1ULL << 32)
#define TYPE_ALPHA_CPU M68K_CPU_TYPE_NAME("alphasmart")
#define REG_BASE 0xfffff000

static M68kCPU *processor;
static MemoryRegion ram, flash, io;
static bool direct_flash;
static MemoryRegion flash_data;
static TCGCPUOps board_tcg;
AlphaMode alpha_mode;
unsigned alpha_hooks;
static unsigned pending_cycles;
static unsigned poll_cycles;
static bool poll_requested;
static uint64_t last_end;
static uint32_t stack_page;
static unsigned stack_cooldown;
static uint64_t stack_evictions;
static uint64_t flash_bytes, flash_updates, flash_switches;
static uint64_t blocks, retries, polls, mmio_exits, copied;
static uint64_t estimated_cycles, interrupts;

/*
 * Charge the preceding block before executing the next one, including
 * chained jumps. Use the native Unicorn adapter's bytes * 3 + 4 estimate.
 * The helper runs before any guest instruction or change to lazy flags.
 */
void HELPER(alpha_block)(CPUM68KState *env, void *opaque)
{
    TranslationBlock *tb = opaque;
    CPUState *cs = env_cpu(env);

    if (tb_cflags(tb) & CF_MEMI_ONLY) {
        /*
         * I/O replay replaces one instruction of a partly executed TB.
         * Drop the unexecuted suffix. The retry itself is already paid
         * for, and cannot be interrupted between the two attempts.
         */
        uint64_t end = tb->pc + tb->size;

        if (end <= last_end && (last_end - end) * 3 <= pending_cycles) {
            pending_cycles -= (last_end - end) * 3;
        }
        retries++;
        return;
    }
    /*
     * Firmware copies flash routines to the top stack page. Leaving
     * even one translation there puts every subsequent stack store
     * through TCG's code invalidation path. Retire cold translations
     * after a short grace period for calls back into the routine.
     * Normal TCG self-modifying code checks remain active throughout.
     */
    if (tb->pc - stack_page < TARGET_PAGE_SIZE) {
        stack_cooldown = 64;
    } else if (unlikely(stack_cooldown) && !--stack_cooldown) {
        alpha_invalidate(stack_page, TARGET_PAGE_SIZE);
        stack_evictions++;
    }
    if (pending_cycles >= poll_cycles || poll_requested) {
        bool leave = alpha_mode == ALPHA_BLOCK;

        polls++;
        poll_requested = false;
        if (!leave) {
            leave = alpha_advance(pending_cycles, env->pending_level,
                                  env->pending_vector);
            estimated_cycles += pending_cycles;
            pending_cycles = 0;
        }
        if (leave) {
            env->pc = tb->pc;
            cs->exception_index = EXCP_INTERRUPT;
            cpu_loop_exit(cs);
        }
    }
    last_end = tb->pc + tb->size;
    pending_cycles += tb->size * 3 + 4;
    blocks++;
}

/* Hooks are installed only by the private, single-CPU Lua runner. */
void HELPER(alpha_point)(CPUM68KState *env, uint32_t pc)
{
    if (alpha_visit(pc)) {
        CPUState *cs = env_cpu(env);

        /* Discount the unexecuted tail, including the stopped opcode. */
        if (pc <= last_end && (last_end - pc) * 3 <= pending_cycles) {
            pending_cycles -= (last_end - pc) * 3;
        }
        env->pc = pc;
        cs->exception_index = EXCP_INTERRUPT;
        cpu_loop_exit(cs);
    }
}

uint32_t HELPER(alpha_access)(CPUM68KState *env, uint32_t pc, uint32_t addr,
                              uint32_t value, uint32_t op)
{
    /* An odd word or long faults before reaching the write bus. */
    if ((op & ALPHA_STORE) && (addr & 1) && (op & ALPHA_SIZE) > 1) {
        return value;
    }
    return alpha_bus(pc, addr, value, op);
}

void alpha_request_exit(void)
{
    cpu_exit(CPU(processor));
}

uint32_t alpha_register(unsigned reg, bool write, uint32_t value)
{
    CPUM68KState *env = &processor->env;
    uint32_t *slot;

    if (reg == ALPHA_SR) {
        if (write) {
            cpu_m68k_set_sr(env, value);
        }
        return env->sr | cpu_m68k_get_ccr(env);
    }
    if (reg == ALPHA_PC) {
        slot = &env->pc;
        if (write) {
            CPU(processor)->halted = false;
        }
    } else {
        g_assert(reg < 16);
        slot = reg < 8 ? &env->dregs[reg] : &env->aregs[reg - 8];
    }
    if (write) {
        *slot = value;
    }
    return *slot;
}

void alpha_flush(void)
{
    tb_flush__exclusive_or_serial();
}

void alpha_invalidate(uint32_t addr, unsigned bytes)
{
    MemoryRegion *region = &ram;
    ram_addr_t start;

    if (addr >= FLASH_BASE) {
        addr -= FLASH_BASE;
        region = &flash;
    }
    if (addr < memory_region_size(region) && bytes) {
        start = memory_region_get_ram_addr(region) + addr;
        tb_invalidate_phys_range(CPU(processor), start, start + bytes - 1);
    }
}

static void request_poll(void)
{
    if (alpha_mode >= ALPHA_EVENT) {
        poll_requested = true;
    } else {
        mmio_exits++;
        cpu_exit(CPU(processor));
    }
}

/* Instruction fetch sees the array even during flash identification. */
static bool board_fill(CPUState *cs, vaddr addr, int size, MMUAccessType type,
                       int index, bool probe, uintptr_t ra)
{
    vaddr page = addr & TARGET_PAGE_MASK;

    if (!direct_flash && addr - FLASH_BASE < memory_region_size(&flash)) {
        bool fetch = type == MMU_INST_FETCH;
        hwaddr phys = fetch ? page : FLASH_DATA + page - FLASH_BASE;

        tlb_set_page(cs, page, phys, fetch ? PAGE_EXEC : PAGE_READ | PAGE_WRITE,
                     index, TARGET_PAGE_SIZE);
        return true;
    }
    return m68k_cpu_tlb_fill(cs, addr, size, type, index, probe, ra);
}

static bool board_interrupt(CPUState *cs, int request)
{
    if (m68k_cpu_exec_interrupt(cs, request)) {
        interrupts++;
        return true;
    }
    return false;
}

static void alpha_cpu_class_init(ObjectClass *oc, const void *data)
{
    CPUClass *cc = CPU_CLASS(oc);

    board_tcg = *cc->tcg_ops;
    board_tcg.tlb_fill = board_fill;
    board_tcg.cpu_exec_interrupt = board_interrupt;
    cc->tcg_ops = &board_tcg;
}

static const TypeInfo alpha_cpu_types[] = {
    {
        .name = TYPE_ALPHA_CPU,
        .parent = M68K_CPU_TYPE_NAME("m68000"),
        .class_init = alpha_cpu_class_init,
    }
};

DEFINE_TYPES(alpha_cpu_types)

static uint64_t board_read(void *opaque, hwaddr addr, unsigned size)
{
    uint64_t value;

    addr += (uintptr_t)opaque;
    value = alpha_read(addr, size);
    /* Let the Neo PLL advance before the next firmware polling loop. */
    if ((addr & 0xffffff00) == REG_BASE + 0x200) {
        request_poll();
    }
    return value;
}

static void board_write(void *opaque, hwaddr addr, uint64_t value,
                        unsigned size)
{
    addr += (uintptr_t)opaque;
    alpha_write(addr, size, value);
    /* Reevaluate the interrupt pins after acknowledging an interrupt. */
    if (addr >= REG_BASE) {
        request_poll();
    }
}

static const MemoryRegionOps board_ops = {
    .read = board_read,
    .write = board_write,
    .endianness = DEVICE_BIG_ENDIAN,
    /* Long transfers on the 68000 need only word alignment. */
    .valid.unaligned = true,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 2,
};

void alpha_changed(const uint8_t *image, unsigned offset, unsigned length)
{
    uint8_t *mirror = memory_region_get_ram_ptr(&flash);

    assert((uint64_t)offset + length <= memory_region_size(&flash));
    if (memcmp(mirror + offset, image + offset, length)) {
        memcpy(mirror + offset, image + offset, length);
        memory_region_flush_rom_device(&flash, offset, length);
        flash_updates++;
        flash_bytes += length;
    }
}

void alpha_flash_mode(bool direct)
{
    if (direct != direct_flash) {
        flash_switches++;
        direct_flash = direct;
        tlb_flush(CPU(processor));
    }
}

uint8_t *alpha_reset(const uint8_t *data, unsigned ram_size,
                     const uint8_t *image, unsigned flash_size)
{
    CPUState *cs = CPU(processor);

    cpu_reset(cs);
    tb_flush__exclusive_or_serial();
    /* Lua chooses AS3000, early Neo or Neo at board.load time. */
    memory_region_transaction_begin();
    memory_region_set_size(&ram, ram_size);
    memory_region_set_size(&flash, flash_size);
    memory_region_set_size(&flash_data, flash_size);
    memory_region_transaction_commit();
    if (memory_region_get_ram_ptr(&ram) != data) {
        memcpy(memory_region_get_ram_ptr(&ram), data, ram_size);
    }
    memcpy(memory_region_get_ram_ptr(&flash), image,
           memory_region_size(&flash));
    stack_page = ram_size - TARGET_PAGE_SIZE;
    stack_cooldown = 0;
    direct_flash = true;
    processor->env.aregs[7] = ldl_be_p(data);
    processor->env.pc = ldl_be_p(data + 4);
    poll_requested = false;
    pending_cycles = 0;
    return memory_region_get_ram_ptr(&ram);
}

void alpha_copy_ram(uint8_t *data)
{
    copied += memory_region_size(&ram);
    memcpy(data, memory_region_get_ram_ptr(&ram), memory_region_size(&ram));
}

bool alpha_halted(void)
{
    return CPU(processor)->halted;
}

/* Called on the sole TCG vCPU thread with the BQL held between runs. */
unsigned alpha_execute(unsigned level, unsigned vector, unsigned budget)
{
    CPUState *cs = CPU(processor);
    CPUM68KState *env = &processor->env;
    unsigned cycles;
    int reason;

    if (level != env->pending_level ||
        (level && vector != env->pending_vector)) {
        m68k_set_irq_level(processor, level, vector);
    }
    if (cs->halted && level <= ((env->sr & SR_I) >> SR_I_SHIFT)) {
        return 0;
    }
    qatomic_set(&cs->exit_request, false);
    bql_unlock();
    if (alpha_mode < ALPHA_BLOCK) {
        int64_t before = icount_get_raw();

        icount_prepare_for_run(cs, budget);
        reason = tcg_cpu_exec(cs);
        icount_process_data(cs);
        cycles = (icount_get_raw() - before) * 12;
    } else {
        poll_cycles = budget * 12;
        reason = tcg_cpu_exec(cs);
        cycles = pending_cycles;
        pending_cycles = 0;
        poll_requested = false;
    }
    bql_lock();
    if (reason != EXCP_INTERRUPT && reason != EXCP_HLT &&
        reason != EXCP_HALTED) {
        error_report("Unexpected TCG exit %d at %08x", reason, env->pc);
        exit(1);
    }
    estimated_cycles += cycles;
    return cycles;
}

static void run_tests(CPUState *cs, run_on_cpu_data unused)
{
    int status = alpha_tests();

    if (getenv("ALPHA_STATS")) {
        fprintf(stderr, "stack_evictions=%" PRIu64 "\n", stack_evictions);
        fprintf(stderr, "flash_bytes=%" PRIu64 " updates=%" PRIu64
                " switches=%" PRIu64 "\n", flash_bytes, flash_updates,
                flash_switches);
        fprintf(stderr, "blocks=%" PRIu64 " retries=%" PRIu64
                " polls=%" PRIu64 " mmio_exits=%" PRIu64
                " copied=%" PRIu64 " cycles=%" PRIu64 " irq=%" PRIu64 "\n",
                blocks, retries, polls, mmio_exits, copied, estimated_cycles,
                interrupts);
    }
    if (status) {
        error_report("AlphaSmart stopped at PC=%08x SR=%04x SP=%08x",
                     processor->env.pc, processor->env.sr,
                     processor->env.aregs[7]);
    }
    cs->halted = true;
    m68k_set_irq_level(processor, 0, 0);
    qemu_system_shutdown_request_with_code(SHUTDOWN_CAUSE_GUEST_SHUTDOWN,
                                           status);
}

static void start_tests(void *opaque, bool running, RunState state)
{
    if (running) {
        async_run_on_cpu(CPU(processor), run_tests, RUN_ON_CPU_HOST_INT(0));
    }
}

static void alpha_init(MachineState *machine)
{
    MemoryRegion *bus = get_system_memory();
    const char *model = getenv("ALPHA_MODEL");
    bool classic = g_strcmp0(model, "as3000") == 0;
    const char *mode = getenv("ALPHA_MODE");
    static const char *const names[] = {
        "copy", "shared", "block", "inline", "event", "direct"
    };
    unsigned index;

    for (index = 0; index < ARRAY_SIZE(names); index++) {
        if (!mode || !strcmp(mode, names[index])) {
            break;
        }
    }
    if (index == ARRAY_SIZE(names) || (!classic && g_strcmp0(model, "neo"))) {
        error_report("Unknown ALPHA_MODE or ALPHA_MODEL");
        exit(1);
    }
    alpha_mode = index;
    if (!!icount_enabled() != (alpha_mode < ALPHA_BLOCK)) {
        error_report("Use -icount shift=0 only for copy and shared modes");
        exit(1);
    }
    if (strcmp(machine->cpu_type, TYPE_ALPHA_CPU)) {
        error_report("AlphaSmart requires the board CPU");
        exit(1);
    }
    processor = M68K_CPU(cpu_create(machine->cpu_type));
    memory_region_init_io(&io, NULL, &board_ops, NULL,
                          "alphasmart.bus", 1ULL << 32);
    memory_region_add_subregion_overlap(bus, 0, &io, -1);
    memory_region_init_ram(&ram, NULL, "alphasmart.ram",
                           0x80000, &error_fatal);
    memory_region_add_subregion(bus, 0, &ram);
    memory_region_init_rom_device(&flash, NULL, &board_ops,
                                  (void *)(uintptr_t)FLASH_BASE,
                                  "alphasmart.flash",
                                  0x400000, &error_fatal);
    memory_region_add_subregion(bus, FLASH_BASE, &flash);
    memory_region_init_io(&flash_data, NULL, &board_ops,
                          (void *)(uintptr_t)FLASH_BASE, "alphasmart.data",
                          memory_region_size(&flash));
    memory_region_add_subregion(bus, FLASH_DATA, &flash_data);
    qemu_add_vm_change_state_handler(start_tests, NULL);
}

static void alpha_class_init(MachineClass *mc)
{
    mc->desc = "AlphaSmart AS3000 and Neo headless benchmark";
    mc->init = alpha_init;
    mc->default_cpu_type = TYPE_ALPHA_CPU;
    mc->max_cpus = 1;
    mc->no_serial = true;
    mc->no_parallel = true;
}

DEFINE_MACHINE("alphasmart", alpha_class_init)
