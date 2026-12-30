#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Inspect the MC68000 exception frame in supervisor RAM.

import struct
import time
from pathlib import Path

from qemu_test import QemuSystemTest


class AddressErrorTest(QemuSystemTest):
    cpu = 'm68000'

    def check_frame(self, code, expected, vector=3):
        self.set_machine('none')
        self.require_device('loader')
        self.require_accelerator('tcg')

        image = bytearray(0x200)
        struct.pack_into('>I', image, vector * 4, 0x100)
        # move.l sp,$800.w ; stop #$2700
        image[0x100:0x108] = bytes.fromhex('21cf 0800 4e72 2700')
        image.extend(bytes.fromhex('2e7c 0000 1000'))  # movea.l #$1000,sp
        image.extend(bytes.fromhex(code))
        program = Path(self.scratch_file('program.bin'))
        program.write_bytes(image)
        self.vm.add_args('-accel', 'tcg', '-m', '1M',
                         '-device', f'loader,file={program},force-raw=on',
                         '-device', 'loader,addr=0x200,cpu-num=0')
        self.vm.launch()

        dump = Path(self.scratch_file('stack.bin'))
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            self.vm.cmd('pmemsave', val=0x800, size=0x800, filename=str(dump))
            memory = dump.read_bytes()
            sp = int.from_bytes(memory[:4], 'big')
            if sp:
                self.assertEqual(sp, 0x1000 - len(expected))
                self.assertEqual(memory[sp - 0x800:], expected)
                return
        self.fail('Exception handler did not record the stack pointer')

    def test_supervisor_branch(self):
        # bra.s $209
        self.check_frame('6001', bytes.fromhex(
            '6016 00000209 6001 2700 00000208'))

    def test_user_jump(self):
        # move.w #$15,sr / jmp $345.w
        self.check_frame('46fc 0015 4ef8 0345', bytes.fromhex(
            '4ef2 00000345 4ef8 0015 0000020c'))

    def test_dbcc(self):
        # moveq #1,d0 / dbf d0,$20b
        self.check_frame('7001 51c8 0001', bytes.fromhex(
            '51d6 0000020b 51c8 2700 0000020a'))

    def test_jsr_displacement(self):
        # jsr 1(pc) faults before stacking the return address.
        self.check_frame('4eba 0001', bytes.fromhex(
            '4eb6 00000209 4eba 2700 00000208'))

    def test_jsr_absolute(self):
        # jsr $345.l
        self.check_frame('4eb9 00000345', bytes.fromhex(
            '4eb6 00000345 4eb9 2700 0000020c'))

    def test_bsr(self):
        # bsr.s $209 has already pushed the return address.
        self.check_frame('6101', bytes.fromhex(
            '6116 00000209 6101 2700 00000209 00000208'))

    def test_rte(self):
        # pea $345.w / move.w #$15,-(sp) / rte
        self.check_frame('4878 0345 3f3c 0015 4e73', bytes.fromhex(
            '4e72 00000345 4e73 0015 00000210'))

    def test_trap(self):
        # trap #0 still stacks only SR and PC.
        self.check_frame('4e40', bytes.fromhex('2700 00000208'), vector=32)


if __name__ == '__main__':
    AddressErrorTest.main()
