"""Production ADX decode-job acceptance using real generated caller/callee code."""

import hashlib

from adx_differential import instrumented, receipt, run_cpu

HASHES=['b854dc266e0bc49f45a8c5621040c538d236e7e88d6f8cffcdde74d6ba84a9fc', '385e7eaac4dd0c8d44bd614ef326fc2df2097c68600ca1dfd792fdc2dc4fe304', '0d36ce7dadf6f871a2d2fc04ae657c9c95780d34882a344354d75e57c61a557f']


def test_actual_decode_job_with_native_blocks(tmp_path):
    raw, elf, out, _ = instrumented(tmp_path)
    def slice(source,start,end):
        return source[source.index(start):source.index(end,source.index(start))]
    job=slice((raw/'unit_00AB.cpp').read_text(),'L_003AC170:\n','L_003AC278:\n')
    mono=slice((raw/'unit_00AF.cpp').read_text(),'L_003BFDE8:\n','L_003BFFC8:\n')
    stereo=slice((raw/'unit_00B0.cpp').read_text(),'L_003C0390:\n','L_003C0748:\n')
    assert [hashlib.sha256(x.encode()).hexdigest() for x in (job,mono,stereo)]==HASHES
    inc=''
    for ns,folder in [('original',raw),('native',out)]:
        inc+='namespace '+ns+' {using namespace ps2;constexpr unsigned kMaxDepth=8;\n'
        inc+='void unit_00AB(Cpu&,unsigned,unsigned);void unit_00AF(Cpu&,unsigned,unsigned);void unit_00B0(Cpu&,unsigned,unsigned);\n'
        for name,entry,body in [
            ('unit_00AF','if(entry!=322)throw std::runtime_error("downmix outside this acceptance");',slice((folder/'unit_00AF.cpp').read_text(),'L_003BFDE8:\n','L_003BFFC8:\n')),
            ('unit_00B0','if(entry!=33)throw std::runtime_error("bad stereo entry");goto L_003C06D8;',slice((folder/'unit_00B0.cpp').read_text(),'L_003C0390:\n','L_003C0748:\n')),
            ('unit_00AB','if(entry==12)goto L_003AC170;if(entry!=13)throw std::runtime_error("bad job entry");goto L_003AC180;',job)]:
            body=body.replace('[[clang::musttail]]','').replace('ps2::at1_native_music::decode_adx_pair(c)','ps2::mono_pair(c)').replace('ps2::at1_native_music::decode_adx_stereo_pair(c)','ps2::stereo_pair(c)')
            inc+='void '+name+'(Cpu &c,unsigned entry,[[maybe_unused]] unsigned depth){'+entry+body+'}\n'
        inc+='}\n'
    (tmp_path/'native_adx_job_aot.inc').write_text(inc)
    result = run_cpu(tmp_path, 'native_adx_job', elf)
    assert result['cases']==232 and result['native_mono_pairs']>0 and result['native_stereo_pairs']>0 and result['preemptions']>0
    receipt('native_adx_job', result)
