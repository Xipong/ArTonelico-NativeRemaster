"""Differential checks for the retail ADX stereo block decoder."""
from adx_differential import STEREO, hooks, leaf, receipt


def test_native_adx_stereo_block_production_binding_and_cpu(tmp_path):
    result = leaf(tmp_path, 'native_adx_stereo_block', STEREO, block=True)
    assert result['cases']==549 and result['native_pairs']>0 and result['preemptions']>0
    result.update(elf_leaf_sha256=hooks.STEREO_BLOCK_ELF_SHA256,aot_sha256=hooks.STEREO_BLOCK_AOT_SHA256)
    receipt('native_adx_stereo_block', result)
