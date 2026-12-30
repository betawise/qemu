tests = []

tests += tcg_tests['multiarch-linux-user']['tests']

tests += {
  'branch-ff.S': {
    'cflags': ['-nostdlib', '-m68000'],
    'qemu_args': ['-cpu', 'm68000'],
  },
  'denormal.c': {},
  'trap.c': {},
}

tests += {
  'branch-ff.S': {
    'test_name': 'branch-ff-m68010',
    'qemu_args': ['-cpu', 'm68010'],
  },
}

if 'qemu-m68k' in emulators
  tcg_tests += {
    'm68k-linux-user': {
      'cc': 'm68k-linux-gnu-gcc',
      'cc_dockerfile': 'debian-all-test-cross',
      'folder': 'm68k',
      'gdb_arch': 'm68k',
      'qemu': emulators['qemu-m68k'],
      'tests': tests,
    }
  }
endif
