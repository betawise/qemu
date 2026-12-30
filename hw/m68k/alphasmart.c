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

static void alpha_cpu_class_init(ObjectClass *oc, const void *data)
{
    CPUClass *cc = CPU_CLASS(oc);

    board_tcg = *cc->tcg_ops;
    board_tcg.tlb_fill = board_fill;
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
        cpu_exit(CPU(processor));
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
        cpu_exit(CPU(processor));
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

void alpha_reset(const uint8_t *data, const uint8_t *image)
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
}

void alpha_copy_ram(uint8_t *data)
{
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
    int64_t before;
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
    before = icount_get_raw();
    icount_prepare_for_run(cs, budget);
    reason = tcg_cpu_exec(cs);
    icount_process_data(cs);
    bql_lock();
    if (reason != EXCP_INTERRUPT && reason != EXCP_HLT &&
        reason != EXCP_HALTED) {
        error_report("Unexpected TCG exit %d at %08x", reason, env->pc);
        exit(1);
    }
    return icount_get_raw() - before;
}

static void run_tests(CPUState *cs, run_on_cpu_data unused)
{
    int status = alpha_tests();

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

    if ((!classic && g_strcmp0(model, "neo")) || !icount_enabled()) {
        error_report("Set ALPHA_MODEL=as3000 or neo and use -icount shift=0");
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
