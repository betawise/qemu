-- SPDX-License-Identifier: GPL-2.0-or-later
-- Exercise QEMU's late instrumentation and session boundaries without ROMs.
local function load(classic, size)
    local path = os.tmpname()
    local file = assert(io.open(path, "wb"))
    file:write(string.pack(">I4I4", 0x30000, 0x1000), string.rep("\255", size - 8))
    file:close()
    local ok, err = pcall(board.load, classic, path, nil, nil, nil, nil, nil,
                          nil, size == 0x200000)
    os.remove(path)
    assert(ok, err)
    assert(#board.storage(false) == size)
    assert(#board.storage(true) == (classic and 0x40000 or 0x80000))
    assert(board.run() == 0 and board.memory(0x2000, 16) == 0)
end

load(true, 0x100000)
board.memory(0x2000, 16, 0x1234)
board.reset()
assert(board.memory(0x2000, 16) == 0x1234)
load(false, 0x200000)
load(false, 0x400000)

-- MOVEQ #42,D0 / MOVE.B D0,(A0) / MOVE.B (A0),D1 / BRA.S *
for i, word in ipairs({0x702a, 0x1080, 0x1210, 0x60fe}) do
    board.memory(0x1000 + (i - 1) * 2, 16, word)
end
board.register("A0", 0x2001)
board.run(20)
board.register("PC", 0x1000)
board.watch(true, 0x2001, 0x2001)
board.run(40)
local address, data, mask = board.watch()
assert(address == 0x2000 and data & 255 == 42 and mask == 255)
assert(board.register("CURPC") == 0x1004)
local calls = 0
board.on_execute(0x1004, function()
    calls = calls + 1
    board.tap(false, 0x2001, 0x2001, function(addr, value, lanes)
        assert(addr == 0x2000 and value & 255 == 42 and lanes == 255)
        return 99
    end)
end)
board.run(60)
assert(calls == 1 and board.register("D1") == 99)
assert(board.memory(0x2001, 8) == 42)
-- The private direct mode must handle this LCD store without MMIO replay.
-- Neither the execution nor the data callback may fire twice.
board.memory(0x1100, 16, 0x1080)
board.memory(0x1102, 16, 0x7207)
board.memory(0x1104, 16, 0x60fe)
board.register("A0", 0x01008001)
board.register("PC", 0x1100)
local stores, executions = 0, 0
board.on_execute(0x1100, function()
    executions = executions + 1
end)
board.tap(true, 0x01008001, 0x01008001, function(_, value, lanes)
    assert(lanes == 255 and value & 255 == 42)
    stores = stores + 1
    return 0x55
end)
board.run(80)
assert(stores == 1 and executions == 1)
assert(board.display(0):byte(1) == 0x55)
assert(board.register("D1") == 7)
print("QEMU session and tap checks passed")
