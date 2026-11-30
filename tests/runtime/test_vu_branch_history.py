"""All VU0 integer branch conditions execute their delayed operand path."""
from vu0_runtime_fixture import run_case

def test_vu_branch_results(tmp_path):
    run_case(tmp_path, 'branch')
