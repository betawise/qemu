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
static unsigned pending_cycles;
static unsigned poll_cycles;
static bool poll_requested;
static uint64_t last_end;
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

void alpha_flash_mode(bool direct, const uint8_t *image)
{
    if (direct != direct_flash) {
        if (direct) {
            size_t size = memory_region_size(&flash);

            memcpy(memory_region_get_ram_ptr(&flash), image, size);
            memory_region_flush_rom_device(&flash, 0, size);
        }
        direct_flash = direct;
        tlb_flush(CPU(processor));
    }
}

uint8_t *alpha_reset(const uint8_t *data, const uint8_t *image)
{
    CPUState *cs = CPU(processor);

    cpu_reset(cs);
    tb_flush__exclusive_or_serial();
    memcpy(memory_region_get_ram_ptr(&ram), data, memory_region_size(&ram));
    memcpy(memory_region_get_ram_ptr(&flash), image,
           memory_region_size(&flash));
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
                           classic ? 0x40000 : 0x80000, &error_fatal);
    memory_region_add_subregion(bus, 0, &ram);
    memory_region_init_rom_device(&flash, NULL, &board_ops,
                                  (void *)(uintptr_t)FLASH_BASE,
                                  "alphasmart.flash",
                                  classic ? 0x100000 : 0x400000, &error_fatal);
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
