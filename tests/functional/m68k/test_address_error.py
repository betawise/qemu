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

    def check_frame(self, code, expected, vector=3, a0=None, d0=None):
        self.set_machine('none')
        self.require_device('loader')
        self.require_accelerator('tcg')

        image = bytearray(0x200)
        struct.pack_into('>I', image, vector * 4, 0x100)
        # Record A0 and D0, then publish SP last and stop.
        image[0x100:0x110] = bytes.fromhex(
            '21c8 0804 21c0 0808 21cf 0800 4e72 2700')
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
                if a0 is not None:
                    self.assertEqual(int.from_bytes(memory[4:8], 'big'), a0)
                if d0 is not None:
                    self.assertEqual(int.from_bytes(memory[8:12], 'big'), d0)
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
            '51d6 0000020b 51c8 2700 0000020a'), d0=1)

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

    def test_word_read(self):
        # movea.w #$901,a0 / move.w (a0),d0
        self.check_frame('307c 0901 3010 4e40', bytes.fromhex(
            '3015 00000901 3010 2700 0000020c'))

    def test_user_long_write(self):
        # movea.w #$901,a0 / move.w #$15,sr / move.l d0,(a0)
        self.check_frame('307c 0901 46fc 0015 2080 4e40', bytes.fromhex(
            '2081 00000901 2080 0015 00000212'))

    def test_pc_relative(self):
        # move.w 1(pc),d0 reads program space.
        self.check_frame('303a 0001 4e40', bytes.fromhex(
            '3036 00000209 303a 2700 00000208'))

    def test_stack_read(self):
        # Set USP to $901, enter user mode and execute RTS.
        self.check_frame('307c 0901 4e60 46fc 0000 4e75 4e40', bytes.fromhex(
            '4e71 00000901 4e75 0000 00000212'))

    def test_postincrement(self):
        # TST.W (A0)+ faults before updating A0.
        self.check_frame('307c 0901 4a58', bytes.fromhex(
            '4a55 00000901 4a58 2700 0000020c'), a0=0x901)

    def test_predecrement(self):
        # CHK.W -(A0),D0 has already updated A0.
        self.check_frame('307c 0903 41a0', bytes.fromhex(
            '41b5 00000901 41a0 2700 0000020e'), a0=0x901)

    def test_move_word_prefetch(self):
        # MOVE.W D0,-(A0) stacks the prefetched MOVEQ.
        self.check_frame('307c 0903 7000 3100 7055', bytes.fromhex(
            '7045 00000901 7055 2704 00000210'), a0=0x901, d0=0)

    def test_move_long_predecrement(self):
        # MOVE.L D0,-(A0) writes the low word first with the old IR.
        self.check_frame('307c 0905 7000 2100 7055', bytes.fromhex(
            '2105 00000903 2100 2704 00000210'), a0=0x905)

    def test_movem_indexed(self):
        # MOVEM.W (A0,D0.W),D0 stacks the index extension address.
        self.check_frame('307c 0901 7000 4cb0 0001 0000', bytes.fromhex(
            '4cb5 00000901 4cb0 2704 00000210'))

    def test_reserved_size(self):
        # ORI with reserved size must trap before reading the immediate.
        self.check_frame('00c0', bytes.fromhex('2700 00000206'), vector=4)

    def test_invalid_destination(self):
        # MOVE.B (A0)+,A1 must trap without changing A0.
        self.check_frame('307c 0901 1258', bytes.fromhex(
            '2700 0000020a'), vector=4, a0=0x901)

    def test_reserved_sr_bits(self):
        self.check_frame('46fc 7fff 4e40', bytes.fromhex(
            '271f 0000020c'), vector=32)

    def test_68020_odd_long(self):
        # The 68020 permits the odd longword read and reaches TRAP #0.
        self.cpu = 'm68020'
        self.check_frame('307c 0901 2010 4e40', bytes.fromhex(
            '2704 0000020e 0080'), vector=32)

    def test_trap(self):
        # trap #0 still stacks only SR and PC.
        self.check_frame('4e40', bytes.fromhex('2700 00000208'), vector=32)


if __name__ == '__main__':
    AddressErrorTest.main()
