"""Shared decoder and actual caption intake; no game assets or GPU required."""
import unittest
from ui_component import ModelTests, native_case, text_program


class NativeUtf8(ModelTests):
    program = tuple(text_program(f'native_{name}_cpu') for name in ('utf8', 'label_utf8', 'quickmenu_utf8'))
    test_decoder_and_caption_consumer = native_case(timeout=15)


if __name__ == '__main__':
    unittest.main()
