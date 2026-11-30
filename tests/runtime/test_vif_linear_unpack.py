"""VIF0 uploads preserve bytes, masks, write cycles and row feedback."""
from vu0_runtime_fixture import run_case


def test_linear_v4_32_unpack(tmp_path):
    run_case(tmp_path, 'unpack')
