"""The independent planner and its real RAM-to-token dialogue consumer."""
import unittest

from ui_component import ModelTests, native_case, text_program


class NativeTextFlow(ModelTests):
    program = (text_program('native_text_flow_cpu'),
               text_program('native_text_flow_consumer', 'native/at1_story_controls.cpp'))
    test_flow_and_dialogue_consumer = native_case(timeout=15)


if __name__ == '__main__':
    unittest.main()
