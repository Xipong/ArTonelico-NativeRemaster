import struct
import unittest

from selector_probe import SelectorProbe


class CraftingPointerTests(SelectorProbe, unittest.TestCase):
    name = 'crafting'
    sources = ('native/at1_crafting_pointer.cpp', 'tests/input/crafting_pointer.cpp')
    flags = ()

    def test_exact_native_consumers(self):
        words = {0x2bf13c:0x3c0f00d0, 0x2bf144:0x11e00003, 0x2bf1d0:0x01af7818,
                 0x2bf5b0:0x240f0001, 0x2bf5bc:0x864f0422, 0x2bf5c8:0x85f00438,
                 0x2bee10:0xdfb00010, 0x2bf40c:0x0c0c5d2d, 0x3174c8:0x240fffff,
                 0x890b90:0xa29410, 0xa294cc+10*4:0x2bf40c}
        data = self.handlers(words, [(0x2bf5b0, 0x2bf5dc), (0x2bf608, 0x2bf610), (0x2bf6ac, 0x2bf6f8)],
                             native_entry=[(0x2bf40c, 0x2bf414), (0x31741c, 0x317510)])
        titles = [0xa293e0,0xa79428,0xa79430,0xa79438,0xa293f0,0xa79440,0xa79448,
                  0xa29400,0xa79450,0xa79458,0xa29410,0xa29420,0xa29430,0xa79460]
        for i, title in enumerate(titles):
            self.assertEqual(struct.unpack_from('<I', data, 0x890b40+i*8-0xff000)[0], title)
        for i, sprite in enumerate((0x412270,0x4122c0,0x412220)):
            addr = 0x417c30+i*48-0xff000
            self.assertEqual(struct.unpack_from('<I',data,addr)[0],sprite)
            self.assertEqual(struct.unpack_from('<hh',data,addr+4),(0,0))
            self.assertEqual(struct.unpack_from('<III',data,addr+12), (25,190,23 if i==2 else 25))
        self.assertEqual(data[0xa29410-0xff000:].split(b'\0',1)[0].decode('cp932'), 'グラスメルク')
        self.exact_contract()


if __name__ == '__main__':
    unittest.main(verbosity=2)
