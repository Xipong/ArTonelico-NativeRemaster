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
        assert 'depth' not in body
        output += 'namespace '+name+' {using namespace ps2; void run(Cpu &c){switch(c.pc){'
        output += ''.join(f'case 0x{pc:x}:goto L_{pc:08X};' for pc in (0x1b248c,0x1b24a0,0x1b24a8,0x1b24b0))
        output += 'default:throw std::runtime_error("bad capture continuation");}\n'+body+'}}\n'
    units={}
    for owner,lo,hi,aot_hash,elf_hash in hooks.SPRITE_SPANS:
        text=(Path(generated)/owner).read_text()
        assert hashlib.sha256(hooks.sprite_block(text,lo,hi).encode()).hexdigest()==aot_hash
        assert hashlib.sha256(image.read(lo,hi-lo)).hexdigest()==elf_hash
        changed=hooks.instrument_sprite_capture(text,owner)
        assert hooks.inverse_sprite_capture(changed)==text
        with pytest.raises(ValueError):hooks.instrument_sprite_capture(changed,owner)
        with pytest.raises(ValueError):hooks.instrument_sprite_capture(text.replace(f'L_{lo:08X}:\n',f'L_{lo:08X}:\n    c.budget -= 1;\n'),owner)
        units[owner]=(text,changed)
    # Run the real wrapper allocation and both saved-return stores. The
    # packet fixture begins at the authenticated writer seam, not the entry.
    first=units['unit_0009.cpp'][0]
    wrapper=hooks.block(first,0x127a88,0x127abc)
    lines=wrapper.splitlines()
    branch=next(line for line in lines if '0x00127AB0u' in line)
    link=branch[branch.index('c.r[31].sd[0] = '):branch.index(';')+1]
    projected=first.split('L_00127ABC:\n',1)[1].split('    st32((c.r[29].w[0] + 340u)',1)[0]
    output+='void field_sprite_stack(ps2::Cpu &c) {using namespace ps2;\n'+'\n'.join(lines[1:3])+link+projected+'}\n'
    for index,name in enumerate(('original_sprite','observed_sprite')):
        first=units['unit_0009.cpp'][index]
        body=first[first.index('L_00127F08:\n'):]
        suffix='    [[clang::musttail]] return unit_000A(c, 1u, depth);\n}\n\n}\n'
        assert body.endswith(suffix)
        body=body[:-len(suffix)]+'    goto L_00128000;\n'
        body+=hooks.block(units['unit_000A.cpp'][index],0x128000,0x128080)
        body+=hooks.block(units['unit_000A.cpp'][index],0x128724,0x128728)
        body+='L_00128728:\n'
        if index:body+='    ps2::at1_scene_capture::sprite_end(c);\n'
        body+='    return;\n'
        assert 'depth' not in body
        output+='namespace '+name+' {using namespace ps2; void run(Cpu &c){'+body+'}}\n'
    (tmp_path/'scene_capture_aot.inc').write_text(output)
    binary=tmp_path/'capture'
    runtime=Path(os.environ.get('AT1_TEST_RUNTIME',ROOT/'upstream/runtime/runtime/include'))
    subprocess.run([os.environ.get('AT1_VISIBILITY_CXX',os.environ.get('CXX','clang++')),'-std=c++20','-O1','-g','-Wall','-Wextra','-Werror','-Wno-misleading-indentation','-Wno-unused-label',
                    '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                    '-I'+str(ROOT/'native'),'-I'+str(runtime),'-I'+str(ROOT/'upstream/runtime/engine/include'),'-I'+str(tmp_path),str(ROOT/'tests/scene_capture_cpu.cpp'),'-o',str(binary)],check=True)
    report=tmp_path/'observation.json'
    subprocess.run([str(binary),str(elf),str(report)],check=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    sprite_report=json.loads(Path(str(report)+'.sprites').read_text())
    assert sprite_report['dma_provenance']['sealed']==1
    assert not sprite_report['dma_provenance']['gif_identity_proven']
    assert sprite_report['dma_provenance']['receipts'][0]['offset']==256
    assert sprite_report['sprite_packet_count']==1 and not sprite_report['sprite_gpu_identity_proven']
    packet=sprite_report['sprite_packets'][0]
    assert len(packet['packet'])==224 and len(packet['transform'])==128
    assert len(packet['view_projection'])==256 and len(packet['model_basis'])==96
    assert len(packet['projected_origin'])==32
    assert len(packet['local_vertices'])==64 and len(packet['projected_vertices'])==64
    assert packet['scratch_offset']==8192+256 and packet['component_index']==3
    data=json.loads(report.read_text())
    assert data['available'] and len(data['actors'])==30
    assert not data['replay_enabled'] and not data['interpolation_enabled']
    assert 'slot0-draw' in data['missing'] and 'background-draw' in data['missing']
    assert data['fallback']=='original-raster'
    assert len(data['context_before'])==1184*2
    assert data['origin_source_address']==0xa0ff98
    assert len(data['origin_before'])==32 and len(data['origin_after'])==32
    assert not data['origin_unchanged'] and not data['actor_generation_identity_proven']
    assert bytes.fromhex(data['origin_before'])[0]^0x80==bytes.fromhex(data['origin_after'])[0]
    assert all(len(actor['bytes'])==432*2 for actor in data['actors'])


def test_scene_capture_delivery():
    sys.path.insert(0, str(ROOT/'tools'))
    import build_windows as build
    import package_port as package
    import resource_profile as profiles
    name='native/at1_scene_capture.hpp'
    assert build.SLICE_NATIVE_SOURCES[name]==name
    assert 'at1_scene_capture.hpp' in package.SLICE_NATIVE_FILES
    import instrument_model_resource_units as model
    base = {'00102298', '0010243C', '001037F0', '001AF104', '001AF14C',
              '00127ABC', '00127CA4', '00127EE0', '00127EFC', '00127F08', '00128728', '001B248C', '001B24B0',
              '003D5B7C', '003D5BB8', '003D5BDC', '003D5C18',
              '003D7064', '003D70DC', '003D7158', '003D7178', '003DBF5C'}
    current = base | {'0010694C', '00126790', '00125C00', '001DB6E8'} | {
        f'{pc:08X}' for rows in model.SITES.values() for pc in rows}
    assert package.RESOURCE_CURRENT_HOOK_PCS == current
    assert package.resource_hook_roster(dict.fromkeys(current, 'recorded hook'))
    assert not package.resource_hook_roster(dict.fromkeys(base, 'missing HSE/model hooks'))
    removed = current - {'00102298'}
    assert not package.resource_hook_roster(dict.fromkeys(removed, 'recorded hook'))
    assert not package.resource_hook_roster(dict.fromkeys(removed | {'0010229C'}, 'wrong PC, same count'))
    assert not package.resource_hook_roster(list(current))
    assert build._NATIVE_SOURCES.direct_native_source(ROOT, ROOT/'upstream/runtime',
        (ROOT/'upstream/runtime/CMakeLists.txt').read_text(), name) == ROOT/name
    assert profiles.adapter_sources(ROOT)[name]==hashlib.sha256((ROOT/name).read_bytes()).hexdigest()
    module='tools/instrument_scene_units.py'
    assert module in package.SLICE_TOOLS
    assert profiles.adapter_sources(ROOT)[module]==hashlib.sha256((ROOT/module).read_bytes()).hexdigest()
    host=(ROOT/'upstream/runtime/host/window.cpp').read_text()
    assert 'at1_scene_capture::configure(!ps2::os::env("PS2_SCENE_CAPTURE").empty(),ps2::frames_run)' in host
    assert 'ps2::os::open(scene_path,"wx")' in host
    assert 'at1_scene_capture::write_report(file)' in host


def test_scene_capture_launcher_target(tmp_path):
    source=(ROOT/'native/port_launcher.cpp').read_text()
    helper=source[source.index('void scene_capture_target('):source.index('void present_capture_targets(')]
    assert 'arg == L"--scene-capture"' in source
    assert 'p.environment[L"PS2_SCENE_CAPTURE"]=p.scene_capture;' in source
    assert source.count('scene_capture_target(p);')==2
    harness=r'''
#include <filesystem>
#include <string>
#include <stdexcept>
#include <cassert>
namespace fs=std::filesystem;using W=std::wstring;
struct Plan{W data=L"/game/user-data",scene_capture;};
void require(bool b,const char*s){if(!b)throw std::runtime_error(s);}
bool within(const W&c,const W&p){return c==p||c.rfind(p+L"/",0)==0;}
void no_reparse(const W&p){require(p.find(L"link")==W::npos,"reparse");}
bool directory(const W&p){return p.find(L"missing")==W::npos;}
constexpr unsigned INVALID_FILE_ATTRIBUTES=~0u,ERROR_FILE_NOT_FOUND=2;
unsigned GetFileAttributesW(const wchar_t*p){return W(p).find(L"existing")!=W::npos?0:INVALID_FILE_ATTRIBUTES;}
unsigned GetLastError(){return ERROR_FILE_NOT_FOUND;}
'''+helper+r'''
int main(){Plan p;scene_capture_target(p);p.scene_capture=L"/game/user-data/new.json";scene_capture_target(p);
for(auto bad:{L"/game/out.json",L"/game/user-data",L"/game/user-data/existing.json",L"/game/user-data/new.ppm",L"/game/user-data/link/new.json",L"/game/user-data/missing/new.json"}){
p.scene_capture=bad;bool rejected=false;try{scene_capture_target(p);}catch(...){rejected=true;}assert(rejected);}}
'''
    unit=tmp_path/'launcher.cpp';unit.write_text(harness);binary=tmp_path/'launcher'
    subprocess.run([os.environ.get('AT1_VISIBILITY_CXX',os.environ.get('CXX','clang++')),'-std=c++20','-Wall','-Wextra','-Werror','-fsanitize=undefined',str(unit),'-o',str(binary)],check=True)
    subprocess.run([str(binary)],check=True)
