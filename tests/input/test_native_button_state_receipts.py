"""The real Win32 receipt binds changed button input and rejects missing input."""
from test_native_input_protocol import check_win32_receipt_dependencies


def test_actual_win32_button_dependency(tmp_path):
    check_win32_receipt_dependencies(tmp_path,('host/native_button_state.hpp',))
