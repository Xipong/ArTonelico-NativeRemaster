import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import pytest
ROOT = Path(__file__).resolve().parents[1]


def test_scene_capture_real_wrapper(tmp_path):
    generated = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not generated or not elf.is_file():
        pytest.skip('original AT1_GENERATED and AT1_ELF required')
    sys.path.insert(0, str(ROOT / 'tools'))
    import instrument_resource_units as hooks
    from game_source_bindings import ElfImage
    image = ElfImage(elf.read_bytes())
    for owner, lo, hi, aot_hash, elf_hash in hooks.CAPTURE_SPANS:
        source = (Path(generated) / owner).read_text()
        assert hashlib.sha256(hooks.block(source,lo,hi).encode()).hexdigest() == aot_hash
        assert hashlib.sha256(image.read(lo,hi-lo)).hexdigest() == elf_hash
    source = (Path(generated) / hooks.CAPTURE_OWNER).read_text()
    observed = hooks.instrument_scene_capture(source)
    assert hooks.inverse_scene_capture(observed) == source
    with pytest.raises(ValueError): hooks.instrument_scene_capture(observed)
    with pytest.raises(ValueError): hooks.instrument_scene_capture(source.replace('L_001B248C:\n', 'L_001B248C:\n    c.budget -= 1;\n'))
    output = ''
    for name, text in [('original_aot',source),('observed_aot',observed)]:
        body = hooks.block(text,0x1b248c,0x1b24c0)
        body = re.sub(r'if \(depth < kMaxDepth\) unit_\w+\(c, \d+u, depth \+ 1u\); else \{ c.pc = (0x[0-9A-F]+u); return; \}',r'callee(c, \1);',body)
        output += 'namespace '+name+' {using namespace ps2; void run(Cpu &c){switch(c.pc){'
        output += ''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in (0x1b248c,0x1b24a0,0x1b24a8,0x1b24b0))
        output += 'default:throw std::runtime_error("bad capture continuation");}\n'+body+'}}\n'
    (tmp_path/'scene_capture_aot.inc').write_text(output)
    binary=tmp_path/'capture'
    runtime=Path(os.environ.get('AT1_TEST_RUNTIME',ROOT/'upstream/runtime/runtime/include'))
    subprocess.run([os.environ.get('AT1_VISIBILITY_CXX',os.environ.get('CXX','clang++')),'-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-Wno-unused-label',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-I'+str(ROOT/'native'),'-I'+str(runtime),'-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(tmp_path),str(ROOT/'tests/scene_capture_cpu.cpp'),'-o',str(binary)],check=True)
    report=tmp_path/'observation.json'
    subprocess.run([str(binary),str(elf),str(report)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    data=json.loads(report.read_text())
    assert data['available'] and len(data['actors'])==30
    assert data['format']=='at1-native-scene-observation-v2'
    assert len(data['context_before'])==1184*2
    assert data['origin_source_address']==0xa0ff98
    assert len(data['origin_before'])==32 and len(data['origin_after'])==32
    assert not data['origin_unchanged'] and not data['actor_generation_identity_proven']
    assert bytes.fromhex(data['origin_before'])[0]^0x80==bytes.fromhex(data['origin_after'])[0]
    assert all(len(actor['bytes'])==432*2 for actor in data['actors'])
