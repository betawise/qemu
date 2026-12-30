// SPDX-License-Identifier: GPL-2.0-or-later
/* Reuse the native board, including its firmware loaders and LCD tests. */
extern "C" {
#include "bridge.h"
}
#include <charconv>
#include "machine.h"
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string_view>
#include <string>
#include <vector>

void CheckBoard(bool classic);
int acceptance_main(int argc, char **argv);
int frames_main(int argc, char **argv);

namespace standalone {
struct Machine::Engine {};
static Machine *active;
static unsigned quantum = 256;
static uint64_t deadline;
static std::exception_ptr failure;
static uint64_t slices;

Machine::Machine() = default;
Machine::~Machine()
{
    if (active == this) {
        active = nullptr;
    }
}

void Machine::Start()
{
    if (board.ram.size() != (board.classic ? 0x40000 : 0x80000) ||
        (board.classic ? board.flash.size() != 0x100000
                       : board.flash.size() != 0x400000 &&
                         board.flash.size() != 0x200000)) {
        throw std::runtime_error("Unsupported board geometry");
    }
    if (active && active != this && alpha_mode != ALPHA_COPY) {
        auto &old = active->board;
        std::ranges::copy(old.ram, old.initialRam.begin());
        old.ram = std::span(old.initialRam).first(old.ram.size());
    }
    active = this;
    auto data = alpha_reset(board.ram.data(), board.ram.size(),
                            board.flash.data(), board.flash.size());
    if (alpha_mode != ALPHA_COPY) {
        board.ram = {data, board.ram.size()};
    }
}

bool Machine::isStopped()
{
    return alpha_halted();
}

static unsigned interrupt_level(const Board &board)
{
    if (board.vz.active()) {
        for (unsigned level = 6; level; --level) {
            if (board.vz.irq_at_level(level)) {
                return level;
            }
        }
    }
    return 0;
}

void Machine::RunUntil(uint64_t end)
{
    if (this != active) {
        throw std::runtime_error("Inactive AlphaSmart board");
    }
    deadline = end;
    unsigned stalled = 0;
    while (board.ticks < end) {
        unsigned level = interrupt_level(board);
        if (!level && alpha_halted()) {
            board.Advance(board.IdleCycles());
            continue;
        }
        unsigned vector = board.vz.irq_vector(level);
        auto before = board.ticks;
        unsigned cycles = alpha_execute(level, vector, quantum);
        ++slices;
        if (failure) {
            std::rethrow_exception(failure);
        }
        if (cycles) {
            board.Advance(cycles);
        } else if (alpha_halted() && board.ticks < end) {
            board.Advance(board.IdleCycles());
        }
        if (alpha_interrupted()) {
            break;
        }
        if (cycles || alpha_halted() || board.ticks != before) {
            stalled = 0;
        } else if (++stalled > 10000) {
            throw std::runtime_error("TCG stopped making progress");
        }
    }
    if (alpha_mode == ALPHA_COPY) {
        alpha_copy_ram(board.ram.data());
    }
}
} /* namespace standalone */

/* Never propagate a C++ exception through generated code. */
extern "C" bool alpha_advance(unsigned cycles, unsigned level, unsigned vector)
{
    auto &board = standalone::active->board;
    try {
        board.Advance(cycles);
        unsigned next = standalone::interrupt_level(board);
        return board.ticks >= standalone::deadline || next != level ||
               (next && board.vz.irq_vector(next) != vector);
    } catch (...) {
        standalone::failure = std::current_exception();
        return true;
    }
}

extern "C" uint64_t alpha_read(uint32_t addr, unsigned size)
{
    auto &machine = *standalone::active;
    return size == 1 ? machine.Fetch<false>(addr) & 255
                     : machine.Fetch<true>(addr);
}

extern "C" void alpha_write(uint32_t addr, unsigned size, uint64_t value)
{
    auto &machine = *standalone::active;
    if (size == 1) {
        machine.Store<false>(addr, value);
    } else {
        machine.Store<true>(addr, value);
    }
    auto &board = machine.board;
    if (addr - standalone::Flash < board.flash.size()) {
        bool direct = board.classic
            ? board.ez.nor.mode == decltype(board.ez.nor.mode)::Array
            : board.nor.ArrayMode();
        alpha_flash_mode(direct, board.flash.data());
    }
}

/* Check MOVE.B (A1)+,(A0) to the Neo LCD without private firmware. */
static int check_lcd_writeback()
{
    standalone::Machine machine;
    constexpr uint16_t program[] = {
        0x41f9, 0x0100, 0x8001, /* LEA LCD data,A0 */
        0x43f8, 0x0800,         /* LEA $800,A1 */
        0x1099, 0x1099,         /* Transfer two successive bytes */
        0x21c9, 0x0804,         /* MOVE.L A1,$804 */
        0x4e72, 0x2700,         /* STOP */
    };
    unsigned pc = 0x1000;

    machine.Store<true>(0, 7);
    machine.Store<true>(2, 0xfff0);
    machine.Store<true>(6, pc);
    machine.Store<true>(0x800, 0x8155);
    for (auto word : program) {
        machine.Store<true>(pc, word);
        pc += 2;
    }
    machine.Start();
    machine.RunUntil(10);
    auto &lcd = machine.board.lcd[0];
    if (!machine.isStopped() || lcd.ram[0] != 0x81 || lcd.ram[1] != 0x55 ||
        standalone::be32(machine.board.ram.data() + 0x804) != 0x802) {
        std::cerr << "LCD data or MOVE source writeback mismatch\n";
        return 1;
    }
    return 0;
}

#ifdef ALPHA_LUA
int lua_main(int argc, char **argv);

static int run_frontend(bool lua)
{
    const char *count = std::getenv("ALPHA_ARGC");
    unsigned size = 0;

    if (!count) {
        return 2;
    }
    auto end = count + std::string_view(count).size();
    auto result = std::from_chars(count, end, size);
    if (result.ec != std::errc{} || result.ptr != end || size > 4096) {
        return 2;
    }
    char name[] = "alphasmart";
    std::vector<char *> args{name};
    for (unsigned i = 0; i < size; i++) {
        auto key = "ALPHA_ARG_" + std::to_string(i);
        char *value = std::getenv(key.c_str());
        if (!value) {
            return 2;
        }
        args.push_back(value);
    }
    args.push_back(nullptr);
    return lua ? lua_main(size + 1, args.data())
               : acceptance_main(size + 1, args.data());
}
#else
extern "C" bool alpha_has_point(uint32_t) { return false; }
extern "C" bool alpha_visit(uint32_t) { return false; }
extern "C" bool alpha_interrupted() { return false; }
extern "C" uint32_t alpha_bus(uint32_t, uint32_t, uint32_t value, unsigned)
{
    return value;
}
#endif

extern "C" int alpha_tests()
{
    char *model = std::getenv("ALPHA_MODEL");
    char *roms = std::getenv("ALPHA_ROMS");
    char *session = std::getenv("ALPHA_SESSION");
    char *mode = std::getenv("ALPHA_TEST");
    char program[] = "alphasmart";
    char *args[] = {program, model, roms, mode, session, nullptr};

    const char *value = std::getenv("ALPHA_QUANTUM");
    if (value) {
        const char *end = value + std::string_view(value).size();
        auto result = std::from_chars(value, end, standalone::quantum);
        if (result.ec != std::errc{} || result.ptr != end ||
            !standalone::quantum || standalone::quantum > 1024) {
            return 2;
        }
    }
    if (!mode) {
        return 2;
    }
#ifdef ALPHA_LUA
    if (std::string_view(mode) == "--lua" && alpha_mode == ALPHA_DIRECT) {
        return run_frontend(true);
    }
    if (std::string_view(mode) == "--native") {
        return run_frontend(false);
    }
#endif
    if (std::string_view(mode) == "--selftest") {
        bool classic = std::string_view(model) == "as3000";
        try {
            CheckBoard(classic);
            return classic ? 0 : check_lcd_writeback();
        } catch (const std::exception &error) {
            std::cerr << error.what() << '\n';
            return 1;
        }
    }
    if (!roms) {
        return 2;
    }
    int status;
    if (std::string_view(mode) == "--frames" && session) {
        args[3] = session;
        args[4] = nullptr;
        status = frames_main(4, args);
    } else if (std::string_view(mode) == "--boot-frames") {
        status = acceptance_main(4, args);
    } else if (std::string_view(mode) == "--benchmark" && session) {
        status = acceptance_main(5, args);
    } else {
        return 2;
    }
    std::cout.flush();
    if (std::getenv("ALPHA_STATS")) {
        std::cerr << standalone::slices << " slices\n";
    }
    return status;
}
