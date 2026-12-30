-- SPDX-License-Identifier: GPL-2.0-or-later
-- Run command sequences on the bus and execute the modified flash.
local function load(classic, size)
    local path = os.tmpname()
    local file = assert(io.open(path, "wb"))
    file:write(string.pack(">I4I4", 0x30000, 0x1000), string.rep("\255", size - 8))
    file:close()
    local ok, err = pcall(board.load, classic, path, nil, nil, nil, nil, nil, nil,
                          size == 0x200000)
    os.remove(path)
    assert(ok, err)
end

load(false, 0x400000)

local function run(pc, stop)
    board.register("PC", pc)
    board.run(board.run() + 20, stop)
    assert(board.register("CURPC") == stop)
end

local function write(address, data)
    -- MOVE.W #data,(A0)
    board.register("A0", address)
    board.memory(0x1000, 16, 0x30bc)
    board.memory(0x1002, 16, data)
    board.memory(0x1004, 16, 0x60fe)
    run(0x1000, 0x1004)
end

local function read(address)
    board.register("A0", address)
    board.memory(0x1000, 16, 0x3010)
    board.memory(0x1002, 16, 0x60fe)
    run(0x1000, 0x1002)
    return board.register("D0") & 0xffff
end

local function unlock()
    write(0x400aaa, 0xaa)
    write(0x400554, 0x55)
end

local function program(address, word)
    unlock()
    write(0x400aaa, 0xa0)
    write(address, word)
    assert(read(address) == word)
end

unlock()
write(0x400aaa, 0x90)
assert(read(0x400000) == 0x20)
write(0x400000, 0xf0)
assert(read(0x400000) == 3)

program(0x480000, 0x7007)
program(0x480002, 0x60fe)
run(0x480000, 0x480002)
assert(board.register("D0") == 7)
program(0x480000, 0x7002)
run(0x480000, 0x480002)
assert(board.register("D0") == 2)
unlock()
write(0x400aaa, 0x80)
unlock()
write(0x480000, 0x30)
assert(read(0x480000) == 0xffff and read(0x480002) == 0xffff)

-- The first sector is 16 KiB on the early Neo.
load(false, 0x200000)
program(0x403ffe, 0x1234)
program(0x404000, 0x5678)
unlock()
write(0x400aaa, 0x80)
unlock()
write(0x400000, 0x30)
assert(read(0x403ffe) == 0xffff and read(0x404000) == 0x5678)

-- AS3000 has an 8-bit chip and completes programming in Advance().
load(true, 0x100000)
local function byte(address, data)
    board.register("A0", address)
    board.memory(0x1000, 16, 0x10bc)
    board.memory(0x1002, 16, data)
    board.memory(0x1004, 16, 0x60fe)
    run(0x1000, 0x1004)
end

byte(0x480000, 0x40)
byte(0x480000, 0x70)
board.run(board.run() + 2)
assert(read(0x480000) == 0x8080)
byte(0x480000, 0xff)
assert(read(0x480000) == 0x70ff)
run(0x480000, 0x480002)
assert(board.register("D0") == 0xffffffff)

-- Activating a read tap after a direct array read must expose the bus.
local taps = 0
board.tap(false, 0x480000, 0x480001, function(address, data, mask)
    assert(address == 0x480000 and data == 0x70ff and mask == 0xffff)
    taps = taps + 1
    return 0x1234
end)
assert(read(0x480000) == 0x1234 and taps == 1)

-- As in the firmware, run a short routine on the top stack page,
-- return to low RAM, then replace the stack routine and call again.
board.memory(0x1200, 16, 0x60fe)
board.memory(0x3ff02, 16, 0x4ef9)
board.memory(0x3ff04, 32, 0x1200)
for _, value in ipairs({7, 2}) do
    board.memory(0x3ff00, 16, 0x7000 + value)
    board.register("PC", 0x3ff00)
    board.run(board.run() + 10)
    assert(board.register("D0") == value)
end
print("Flash views, code replacement and erase passed")
