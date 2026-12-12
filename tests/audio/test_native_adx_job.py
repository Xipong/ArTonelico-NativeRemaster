"""Production ADX decode-job acceptance using real generated caller/callee code."""
from adx_differential import instrumented, receipt, run_cpu, write_job_oracle


def test_actual_decode_job_with_native_blocks(tmp_path):
    _, elf, product = instrumented()
    write_job_oracle(tmp_path / 'native_adx_job_aot.inc', product)
    result = run_cpu(tmp_path, 'native_adx_job', elf)
    assert result['cases'] == 232
    assert result['native_mono_pairs'] > 0 and result['native_stereo_pairs'] > 0
    assert result['preemptions'] > 0
    receipt('native_adx_job', result)
