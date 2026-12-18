"""Independent settings view model and the actual source-bound decorator."""
import unittest
from ui_component import ENGINE, HOST, RUNTIME, ModelTests, native_case, text_program


class NativePcSettingsModel(ModelTests):
    program = tuple(text_program(f'native_pc_settings_{name}_cpu', includes=(RUNTIME, ENGINE, 'native', HOST))
                    for name in ('model', 'adapter'))
    test_model_and_actual_adapter = native_case(timeout=15)


if __name__ == '__main__':
    unittest.main()
