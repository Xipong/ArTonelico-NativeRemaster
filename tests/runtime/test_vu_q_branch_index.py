"""Q results through real VIF uploads, branch joins and code replacement."""
from vu0_runtime_fixture import run_case

def test_vu_q_branch_results(tmp_path):
    run_case(tmp_path, 'q')
