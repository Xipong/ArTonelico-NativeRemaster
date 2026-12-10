"""Differential checks for the retail ADX block decoder."""
from adx_differential import MONO, leaf, receipt


def test_native_adx_block_production_binding_and_cpu(tmp_path):
    result = leaf(tmp_path, 'native_adx_block', MONO, block=True)
    assert result['cases']==546 and result['native_pairs']>0 and result['preemptions']>0
    receipt('native_adx_block', result)
