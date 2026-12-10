"""Differential checks for the retail ADX stereo decoder."""
from adx_differential import STEREO, leaf, receipt


def test_native_adx_stereo_production_binding_and_cpu(tmp_path):
    result = leaf(tmp_path, 'native_adx_stereo', STEREO)
    assert result['cases']==2603 and result['native_pairs']>2587 and result['preemptions']>0
    receipt('native_adx_stereo', result)
