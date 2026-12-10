import unittest

from selector_probe import SelectorProbe


class PointerTests(SelectorProbe, unittest.TestCase):
    name = 'choice'
    sources = ('native/at1_pointer.cpp', 'tests/input/choice_pointer.cpp')
    flags = ('-pthread',)

    def test_choice_descriptor_lifetime(self):
        self.execute('lifetime', ('native/at1_pointer_runtime.cpp', 'tests/input/choice_lifetime.cpp'))

    def test_exact_native_consumers(self):
        words = {0x11e830:0x27bdfff0, 0x11e84c:0x948f040c, 0x11e860:0x31ef0200,
                 0x18bf90:0xadcf0004, 0x18c060:0xa62f5818,
                 0x2bedc0:0x02337818, 0x2bedd4:0xc6010434, 0x2bede4:0x0280202d,
                 0x2bf40c:0x0c0c5d2d, 0x890b90:0x00a29410,
                 0xa294cc+(14-4)*4:0x002bf40c}
        self.handlers(words, [(0x18c03c, 0x18c0d4)])
        self.exact_contract()


if __name__ == '__main__':
    unittest.main(verbosity=2)
