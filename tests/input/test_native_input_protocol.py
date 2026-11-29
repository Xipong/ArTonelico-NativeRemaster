"""ABI and staged host-header closure; no SDL/game dependencies or input policy."""
from pathlib import Path
import os
import hashlib
import json
import re
import shlex
import shutil
import subprocess
import sys
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[2]
HOST=ROOT/'upstream/runtime/host'
EE_CONSUMER=Path('tests/runtime/test_ee_hotload.py')
WIN32_CONSUMER=Path('tests/run_desktop_input.py')
sys.path.insert(0,str(ROOT/'tools'))
import package_port


def test_value_abi_and_isolated_host_header_closure(tmp_path):
    staged_host=tmp_path/'host';staged_host.mkdir()
    for name in ('native_input_protocol.hpp','desktop_pointer.hpp','native_input_coordinates.hpp'):
        shutil.copyfile(HOST/name,staged_host/name)
    geometry=tmp_path/'runtime/include/native_input_geometry.hpp';geometry.parent.mkdir(parents=True)
    shutil.copyfile(ROOT/'upstream/runtime/runtime/include/native_input_geometry.hpp',geometry)
    shutil.copyfile(ROOT/'tests/input/native_input_protocol_legacy.hpp',tmp_path/'legacy.hpp')
    fields={
      'DragRegion':['target','bounds'],
      'Surface':['kind','generation','frame','can_advance','can_cancel','can_adjust','drag_owner','drag_regions'],
      'PointerCommand':['action','generation','frame','x','y','presented_frame','gesture','target'],
      'PointerResult':['owned','buttons','generation'],
    }
    code='#include "native_input_protocol.hpp"\n#include "legacy.hpp"\n#include <cstddef>\n#include <type_traits>\n'
    for t,names in fields.items():
        comparison='>=' if t=='Surface' else '=='
        code+=f'static_assert(sizeof(desktop_input::{t}){comparison}sizeof(original_input::{t}));\n'
        code+=f'static_assert(alignof(desktop_input::{t})==alignof(original_input::{t}));\n'
        code+=f'static_assert(std::is_standard_layout_v<desktop_input::{t}> && std::is_trivially_copyable_v<desktop_input::{t}> && std::is_aggregate_v<desktop_input::{t}>);\n'
        for n in names:code+=f'static_assert(offsetof(desktop_input::{t},{n})==offsetof(original_input::{t},{n}));\n'
    code+='static_assert(offsetof(desktop_input::Surface,space)>=sizeof(original_input::Surface));\n'
    code+='static_assert(desktop_input::Surface{}.space==desktop_input::PointerSpace::source_scene);\n'
    code+='static_assert(offsetof(desktop_input::Surface,geometry_serial)>=sizeof(original_input::Surface));\n'
    code+='static_assert(desktop_input::Surface{}.geometry_serial==0 && desktop_input::Surface{}.geometry_image==0);\n'
    for t,names in {'SurfaceKind':['none','dialogue','menu'],'PointerAction':['activate','cancel','increment','decrement','position']}.items():
        code+=f'static_assert(std::is_same_v<std::underlying_type_t<desktop_input::{t}>,std::underlying_type_t<original_input::{t}>>);\n'
        for n in names:code+=f'static_assert(int(desktop_input::{t}::{n})==int(original_input::{t}::{n}));\n'
    # Queue policy remains in the existing transport. Compile from staged headers
    # only; no repository include paths may silently supply missing dependencies.
    code+='static_assert(std::is_standard_layout_v<desktop_input::HostEnvironment> && std::is_trivially_copyable_v<desktop_input::HostEnvironment>);\n'
    code+='#include "desktop_pointer.hpp"\nint main(){desktop_input::PointerBridge bridge;bridge.clear();return 0;}\n'
    source=tmp_path/'contract.cpp';source.write_text(code)
    binary=tmp_path/'contract'
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-Wall','-Wextra','-Werror','-pthread','-I'+str(staged_host),str(source),'-o',str(binary)],check=True,timeout=30,cwd=tmp_path)
    subprocess.run([str(binary)],check=True,timeout=10)


def test_source_command_values_and_surface_prefix_remain_unchanged():
    # Frozen command ABI/defaults from desktop_pointer.hpp blob457def46.
    # Surface gains a tagged host-only tail; source consumers retain the exact
    # PointerCommand, result and original aggregate prefix.
    legacy=(ROOT/'tests/input/native_input_protocol_legacy.hpp').read_text().split('namespace original_input {\n',1)[1].rsplit('}\n',1)[0]
    current=(HOST/'native_input_protocol.hpp').read_text().split('namespace desktop_input {\n',1)[1].rsplit('} // namespace desktop_input\n',1)[0]
    def declaration(source,name):
        source=re.sub(r'//[^\n]*','',source)
        start=re.search(r'\b(?:struct|enum class)\s+'+name+r'\b',source).start()
        opening=source.index('{',start);depth=0
        for end in range(opening,len(source)):
            depth+=(source[end]=='{')-(source[end]=='}')
            if not depth:return re.sub(r'\s+','',source[start:end+1])
        raise AssertionError('unclosed value declaration')
    for name in ('SurfaceKind','PointerAction','DragRegion','PointerCommand','PointerResult'):
        assert declaration(current,name)==declaration(legacy,name)
    surface=declaration(current,'Surface').replace('PointerSpacespace{PointerSpace::source_scene};','').replace('boolworld_pick{};','').replace('std::uint64_tgeometry_serial{},geometry_image{};','')
    assert surface==declaration(legacy,'Surface')
    assert "external" not in current.split("struct HostEnvironment",1)[1]


def test_source_package_collector_preserves_new_host_dependency(tmp_path):
    root=tmp_path/'runtime';(root/'host').mkdir(parents=True)
    names=['host/desktop_pointer.hpp','host/native_input_protocol.hpp','host/native_input_coordinates.hpp',
           'runtime/include/native_input_geometry.hpp']
    for name in names:
        (root/name).parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(ROOT/'upstream/runtime'/name,root/name)
    files={name:package_port.digest(root/name) for name in names}
    snapshot={'format':'at1-source-tree-v1','base_revision':'0'*40,'root_prefix':'','files':files,'diff_sha256':'0'*64}
    identity={'revision':snapshot['base_revision'],'root_prefix':'','source_files':files,'modified_files':{},'diff_sha256':snapshot['diff_sha256'],'binding_format':snapshot['format'],'manifest_sha256':hashlib.sha256(json.dumps(snapshot,sort_keys=True,ensure_ascii=False,separators=(',',':')).encode()).hexdigest()}
    payload=package_port.Payload()
    # Only Git tree enumeration is supplied; actual source filtering, file reads,
    # archive path mapping and hash inventory execute unchanged.
    with patch.object(package_port,'git',return_value=('\0'.join(names)+'\0').encode()):
        package_port.add_source_tree(payload,root,identity,'upstream/runtime')
    assert set(payload.files)=={'upstream/runtime/'+name for name in names}
    for name in names:
        assert payload.inventory['upstream/runtime/'+name]==package_port.binding(root/name)



def load_consumer(path):
    import importlib.util
    spec=importlib.util.spec_from_file_location('receipt_'+path.stem,ROOT/path)
    module=importlib.util.module_from_spec(spec);spec.loader.exec_module(module);return module


def stage_consumer_sources(tmp_path,current):
    project=tmp_path/'project';runtime=project/'upstream/runtime'
    for name in ('host/window.cpp','host/keymap.cpp','host/keymap.hpp','host/desktop_input.hpp','host/native_snapshot.hpp','host/at1_host_input.hpp','host/at1_cursor.hpp','runtime/src/hw.cpp','runtime/src/kernel.cpp','runtime/src/system.cpp','runtime/src/dispatch.cpp','runtime/src/os.cpp','runtime/src/quick_keys.inc','runtime/include/example.hpp'):
        p=runtime/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('// isolated receipt input\n')
    for path in (EE_CONSUMER,WIN32_CONSUMER,'tests/ee_hotload.cpp','tests/ee_hotload_stubs.cpp',
                 'tests/ee_pending_gcc.hpp','tests/desktop_input_win32.cpp'):
        p=project/path;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('// isolated receipt input\n')
    (project/'native').mkdir();(project/'native/at1_input_prompts.hpp').write_text('// input prompt fixture\n')
    (runtime/'host/desktop_pointer.hpp').write_bytes((HOST/'desktop_pointer.hpp').read_bytes() if current else b'// historical self-contained transport\n')
    if current:
        for name in ('native_input_protocol.hpp','native_input_coordinates.hpp'):
            (runtime/'host'/name).write_bytes((HOST/name).read_bytes())
        (runtime/'runtime/include/native_input_geometry.hpp').write_bytes((ROOT/'upstream/runtime/runtime/include/native_input_geometry.hpp').read_bytes())
    return project,runtime


def test_actual_ee_receipt_source_inventory(tmp_path):
    from types import SimpleNamespace
    # Execute the original consumer, with only its compiler/executable boundary
    # replaced. This proves metadata flow, not EE gameplay or compilation.
    consumer=load_consumer(EE_CONSUMER)
    for current in (False,True):
        base=tmp_path/str(current);project,runtime=stage_consumer_sources(base,current)
        out=base/'out';out.mkdir()
        with patch.object(consumer,'__file__',str(project/EE_CONSUMER)), patch.dict(os.environ,{'AT1_RUNTIME':str(runtime),'CXX':'fake-cxx'},clear=True), patch.object(consumer.subprocess,'run',return_value=SimpleNamespace(returncode=0,stdout='hot-load cache: 0 failed',stderr='')) as run:
            consumer.test_ee_hotload(out)
            receipt=json.loads((out/'ee-hotload.json').read_text())
            key=str(runtime/'host/native_input_protocol.hpp')
            assert (key in receipt['sources'])==current
            if current:assert receipt['sources'][key]==hashlib.sha256((runtime/'host/native_input_protocol.hpp').read_bytes()).hexdigest()
            geometry=runtime/'runtime/include/native_input_geometry.hpp'
            assert (str(geometry) in receipt['sources'])==current
            if current:assert receipt['sources'][str(geometry)]==hashlib.sha256(geometry.read_bytes()).hexdigest()
            assert len(run.call_args_list)==2
            if current:
                import pytest
                for required in (runtime/'host/native_input_protocol.hpp',geometry):
                    original=required.read_bytes();required.unlink()
                    with pytest.raises(FileNotFoundError):consumer.test_ee_hotload(out)
                    assert len(run.call_args_list)==2 # refused before compiler boundary
                    required.write_bytes(original)


def test_actual_win32_receipt_source_inventory(tmp_path):
    from types import SimpleNamespace
    consumer=load_consumer(WIN32_CONSUMER)
    for current in (False,True):
        base=tmp_path/str(current);project,runtime=stage_consumer_sources(base,current)
        sdk=base/'sdk';sdl=sdk/'ps2-native-deps/windows-x64/sdl2/bin';sdl.mkdir(parents=True);(sdl/'SDL2.dll').write_bytes(b'fixture-not-executable')
        out=base/'out';out.mkdir();(out/'desktop-input.exe').write_bytes(b'fixture-not-executable')
        environment={'AGENT_OUT_DIR':str(out),'AGENT_RUN_DIR':str(out)}
        with patch.object(consumer,'__file__',str(project/WIN32_CONSUMER)), patch.dict(os.environ,environment,clear=True), patch.object(sys,'argv',[WIN32_CONSUMER.name,'--runtime',str(runtime),'--sdk-root',str(sdk)]), patch.object(consumer,'winpath',side_effect=lambda p:str(p)), patch.object(consumer.subprocess,'run',return_value=SimpleNamespace(returncode=0,stdout='',stderr='')) as run:
            assert consumer.main()==0
            receipt=json.loads((out/'desktop-input-receipt.json').read_text())
            key=str(runtime/'host/native_input_protocol.hpp')
            assert (key in receipt['sources'])==current
            if current:assert receipt['sources'][key]==hashlib.sha256((runtime/'host/native_input_protocol.hpp').read_bytes()).hexdigest()
            geometry=runtime/'runtime/include/native_input_geometry.hpp'
            assert (str(geometry) in receipt['sources'])==current
            if current:assert receipt['sources'][str(geometry)]==hashlib.sha256(geometry.read_bytes()).hexdigest()
            assert len(run.call_args_list)==3
            if current:
                import pytest
                for required in (runtime/'host/native_input_protocol.hpp',geometry):
                    original=required.read_bytes();required.unlink()
                    with pytest.raises(FileNotFoundError):consumer.main()
                    assert len(run.call_args_list)==3
                    required.write_bytes(original)
