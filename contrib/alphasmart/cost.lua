-- SPDX-License-Identifier: GPL-2.0-or-later
-- Compare fixed guest work, independent of each core's cycle estimates.
local mode = assert(arg[1])
if mode == "startup" then
    return
end
local iterations = 300000
local path = os.tmpname()
local file = assert(io.open(path, "wb"))
file:write(string.pack(">I4I4", 0x30000, 0x1000), string.rep("\255", 0x400000 - 8))
file:close()
local ok, err = pcall(board.load, false, path)
if mode == "restore" and ok then
    local ram = os.tmpname()
    board.memory(0x2000, 32, 0x12345678)
    local saved = assert(io.open(ram, "wb"))
    saved:write(board.storage(true))
    saved:close()
    local start = os.clock()
    for i = 1, 10 do
        board.memory(0x2000, 32, i)
        board.load(false, path, ram)
        assert(board.memory(0x2000, 32) == 0x12345678)
        assert(board.register("SP") == 0x30000)
    end
    print(mode, (os.clock() - start) / 10, 10)
    os.remove(ram)
    os.remove(path)
    return
end
os.remove(path)
assert(ok, err)

-- MOVE.L (A0),D1 / ADDQ.L #1,D1 / MOVE.L D1,(A0) / SUBQ.L #1,D0 /
-- BNE.S loop / BRA.S *
local code = {0x2210, 0x5281, 0x2081, 0x5380, 0x66f6, 0x60fe}
for index, word in ipairs(code) do
    board.memory(0x1000 + (index - 1) * 2, 16, word)
end
local calls = 0
local function count()
    calls = calls + 1
end
local function run(n)
    board.memory(0x2000, 32, 0)
    board.register("A0", 0x2000)
    board.register("D0", n)
    board.register("PC", 0x1000)
    board.run(board.run() + 1000000, 0x100a)
    assert(board.register("CURPC") == 0x100a)
    assert(board.memory(0x2000, 32) == n)
    assert(board.register("D0") == 0 and board.register("D1") == n)
end

run(10)
local expected = 0
if mode == "stack" then
    board.stack(0x2f000, 0x2ffff)
elseif mode == "read" or mode == "write" then
    board.tap(mode == "write", 0x2000, 0x2001, count)
    expected = iterations
elseif mode == "miss" then
    board.tap(true, 0x2200, 0x2201, count)
elseif mode == "execute" then
    if board.on_execute then
        board.on_execute(0x1002, count)
    else
        board.tap(false, 0x1002, 0x1003, count)
    end
    expected = iterations
else
    assert(mode == "plain")
end
local start = os.clock()
run(iterations)
local elapsed = os.clock() - start
assert(calls == expected, calls)
if mode == "stack" then
    assert(board.stack() == 0x30000)
end
print(mode, elapsed, calls)
