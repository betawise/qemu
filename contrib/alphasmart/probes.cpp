// SPDX-License-Identifier: GPL-2.0-or-later
/* One Lua session owns the single vCPU and its translated code. */
extern "C" {
#include "bridge.h"
}
#include "instrumentation.h"
#include <map>
#include <set>
#include <vector>

namespace standalone {
namespace {
Instrumented *probe;
std::map<u32, std::vector<std::function<void()>>> observers;
std::set<u32> sites;
std::span<const u32> stops;
bool paused;
bool retranslate;
u32 tap_pc;
std::optional<u32> retry;

void add_site(u32 pc)
{
    if (sites.insert(pc).second) {
        if (probe->inTap) {
            retranslate = true;
        } else {
            alpha_invalidate(pc, 2);
        }
    }
}

bool interrupted()
{
    return paused || retranslate || probe->nextPC || probe->exited ||
           probe->callbackError || probe->hit;
}

u32 observe(bool write, u32 addr, u32 value, unsigned size)
{
    if (size == 4) {
        u32 high = probe->Notify(write, addr, value >> 16, 0xffff);
        u32 low = probe->Notify(write, addr + 2, value, 0xffff);
        return (high << 16) | low;
    }
    if (size == 2) {
        return probe->Notify(write, addr, value, 0xffff);
    }
    u16 data = probe->Notify(write, addr & ~1u, (value & 255) * 257,
                             addr & 1 ? 0xff : 0xff00);
    return addr & 1 ? data & 255 : data >> 8;
}
}

void Instrumented::Start()
{
    probe = this;
    Machine::Start();
    paused = false;
    retry.reset();
    hit.reset();
    nextPC.reset();
    callbackError = nullptr;
    retranslate = false;
}

u32 Instrumented::ProgramCounter() const
{
    return inTap ? tap_pc : alpha_register(ALPHA_PC, false, 0);
}

u32 Instrumented::getSP() const
{
    return alpha_register(ALPHA_A7, false, 0);
}

void Instrumented::Resume(u32 pc)
{
    alpha_register(ALPHA_PC, true, pc);
}

u32 Instrumented::Register(std::string_view name, std::optional<u32> value)
{
    if (name == "PC" || name == "CURPC") {
        if (value) {
            if (inTap) {
                nextPC = *value;
            } else {
                Resume(*value);
            }
        }
        return ProgramCounter() + (name == "PC" && !inTap && isStopped()
                                   ? 2 : 0);
    }
    unsigned reg;
    if (name == "SR") {
        reg = ALPHA_SR;
    } else if (name == "SP") {
        reg = ALPHA_A7;
    } else if (name.size() == 2 && name[1] >= '0' && name[1] <= '7' &&
               (name[0] == 'A' || name[0] == 'D')) {
        reg = (name[0] == 'A' ? 8 : 0) + name[1] - '0';
    } else {
        throw std::invalid_argument("unknown register");
    }
    return alpha_register(reg, value.has_value(), value.value_or(0));
}

void Instrumented::AddProbe(bool write, u32 first, u32 last)
{
    unsigned flag = write ? ALPHA_WRITE : ALPHA_READ;

    /* Reads also observe the opcode at execution, never a prefetch. */
    if (!(alpha_hooks & flag) || (!write && first < 0x800000)) {
        retranslate = true;
    }
    alpha_hooks |= flag;
}

void Instrumented::OnExecute(u32 pc, std::function<void()> fn)
{
    add_site(pc);
    observers[pc].push_back(std::move(fn));
}

void Instrumented::Invalidate(u32 addr, int width)
{
    if (addr < board.ram.size()) {
        if (inTap) {
            retranslate = true;
        } else {
            alpha_invalidate(addr, width / 8);
        }
    }
}

void Instrumented::Run(uint64_t end, std::span<const u32> pcs,
                       void (*poll)(Board &))
{
    if (inTap) {
        throw std::logic_error("recursive execution in bus tap");
    }
    paused = false;
    hit.reset();
    stops = pcs;
    std::ranges::for_each(stops, add_site);
    unsigned flags = alpha_hooks & ~ALPHA_WATCH;
    if (watch) {
        flags |= ALPHA_WATCH | (watchWrites ? ALPHA_WRITE : ALPHA_READ);
    }
    if (flags != alpha_hooks) {
        alpha_hooks = flags;
        retranslate = true;
    }
    while (!exited && !paused && !hit && board.ticks < end) {
        if (retranslate) {
            alpha_flush();
            retranslate = false;
        }
        if (poll) {
            poll(board);
        }
        RunUntil(poll ? std::min(end, board.ticks + 32) : end);
        if (callbackError) {
            std::rethrow_exception(std::exchange(callbackError, {}));
        }
        if (nextPC) {
            Resume(*nextPC);
            nextPC.reset();
        }
    }
    stops = {};
}

extern "C" bool alpha_interrupted()
{
    return probe && interrupted();
}

extern "C" bool alpha_has_point(u32 pc)
{
    return probe && (sites.contains(pc) ||
                     probe->watched[false][pc >> 8 & 65535]);
}

extern "C" bool alpha_visit(u32 pc)
{
    if (std::ranges::find(stops, pc) != stops.end()) {
        paused = true;
        return true;
    }
    if (retry == pc) {
        retry.reset();
        return false;
    }
    tap_pc = pc;
    if (probe->watched[false][pc >> 8 & 65535]) {
        observe(false, pc, probe->Fetch<true>(pc), 2);
    }
    auto it = observers.find(pc);
    if (it != observers.end() && !probe->callbackError) {
        probe->inTap = true;
        try {
            auto &callbacks = it->second;
            for (size_t i = 0, count = callbacks.size(); i < count; ++i) {
                auto callback = callbacks[i];
                callback();
            }
        } catch (...) {
            probe->callbackError = std::current_exception();
        }
        probe->inTap = false;
    }
    /*
     * A callback may add a probe for this instruction. Translate it
     * again without repeating the observer that requested the change.
     */
    if (retranslate && !probe->nextPC) {
        retry = pc;
    }
    return interrupted();
}

extern "C" u32 alpha_bus(u32 pc, u32 addr, u32 value, unsigned op)
{
    bool write = op & ALPHA_STORE;
    unsigned size = op & ALPHA_SIZE;
    auto &pages = probe->watched[write];

    if (!probe->watch && !pages[addr >> 8 & 65535] &&
        !pages[(addr + size - 1) >> 8 & 65535]) {
        if (write && probe->stack && addr <= probe->stack->last &&
            addr + size > probe->stack->first) {
            u32 first = std::max(addr, probe->stack->first);
            probe->lowestSP = std::min({probe->lowestSP, first,
                                        probe->getSP()});
        }
        return value;
    }
    tap_pc = pc;
    value = observe(write, addr, value, size);
    if (interrupted()) {
        alpha_request_exit();
    }
    return value;
}
} /* namespace standalone */
