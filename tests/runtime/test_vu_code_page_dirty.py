"""MPG changes and checkpoint restore take effect in observable VU0 output."""
from vu0_runtime_fixture import run_case

def test_mpg_replacement_wrap_and_restore(tmp_path):
    run_case(tmp_path, 'replacement')

def test_native_ingress_preserves_transport_and_refuses_retired_geometry(tmp_path):
    run_case(tmp_path, 'ingress')
