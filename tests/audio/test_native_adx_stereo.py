"""Differential checks for the retail ADX stereo decoder."""
from adx_differential import STEREO, hooks, leaf, receipt


def test_native_adx_stereo_production_binding_and_cpu(tmp_path):
    result = leaf(tmp_path, 'native_adx_stereo', STEREO)
    assert result['cases']==2603 and result['native_pairs']>2587 and result['preemptions']>0
    result.update(elf_leaf_sha256=hooks.STEREO_PAIR_ELF_SHA256,aot_sha256=hooks.STEREO_PAIR_AOT_SHA256)
    receipt('native_adx_stereo', result)
