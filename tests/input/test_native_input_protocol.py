"""Pointer actions, context retirement and exported-source delivery."""
from pathlib import Path
import os
import hashlib
import json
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


def test_pointer_commands_roundtrip_and_retire_on_context_change(tmp_path):
    source = tmp_path / 'protocol.cpp'
    source.write_text(r'''
#include "desktop_pointer.hpp"
#include <cassert>
#include <vector>
using namespace desktop_input;
int main() {
    PointerBridge bridge;
    HostEnvironment environment{};
    environment.published = environment.focused = true;
    environment.viewport_revision = 7;
    bridge.publish_environment(environment);
    Surface surface{};
    surface.kind = SurfaceKind::menu;
    surface.generation = 17;
    surface.frame = 40;
    surface.can_cancel = surface.can_adjust = true;
    bridge.publish(surface);
    PointerCommand command{};
    auto clicked = bridge.click(41, 12000, 34000, false);
    assert(clicked.owned && !clicked.buttons);
    assert(bridge.take(41, surface.generation, command));
    assert(command.action == PointerAction::activate);
    assert(command.x == 12000 && command.y == 34000);
    assert(command.frame == 41 && command.presented_frame == 40);
    assert(command.generation == surface.generation);
    assert(!bridge.take(41, surface.generation, command));
    for (int direction : {-1, 1}) {
        bridge.wheel(41, 5000, 6000, direction);
        assert(bridge.take(41, surface.generation, command));
        assert(command.action == (direction < 0 ? PointerAction::decrement : PointerAction::increment));
        assert(command.x == 5000 && command.y == 6000);
    }
    // Cancel replaces pending activation; the old action cannot leak afterwards.
    bridge.click(41, 12000, 34000, false);
    bridge.click(41, 1000, 2000, true);
    assert(bridge.take(41, surface.generation, command));
    assert(command.action == PointerAction::cancel);
    assert(!bridge.take(41, surface.generation, command));
    // Deferred delivery obeys the same context checks as synchronous delivery.
    std::vector<PointerDispatch> delayed;
    bridge.set_event_sink([&](const PointerDispatch &value) { delayed.push_back(value); });
    bridge.click(41, 15000, 25000, false);
    assert(delayed.size() == 1);
    assert(bridge.submit(delayed.back(), 41));
    assert(bridge.take(41, surface.generation, command));
    assert(command.action == PointerAction::activate && command.x == 15000);
    bridge.click(41, 16000, 26000, false);
    environment.focused = false;
    bridge.publish_environment(environment);
    assert(!bridge.submit(delayed.back(), 41));
    assert(!bridge.take(41, surface.generation, command));
    environment.focused = true;
    bridge.publish_environment(environment);
    assert(!bridge.submit(delayed.back(), 41)); // regaining focus cannot revive a click
    bridge.publish(surface);
    bridge.click(41, 17000, 27000, false);
    const auto previous = delayed.back();
    ++environment.viewport_revision;
    bridge.publish_environment(environment);
    bridge.publish(surface);
    assert(!bridge.submit(previous, 41));
    bridge.click(41, 18000, 28000, false);
    assert(!bridge.submit(delayed.back(), 44)); // stale source event
    bridge.clear();
    assert(!bridge.submit(delayed.back(), 41));
}
''')
    binary = tmp_path / 'protocol'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
                    '-Wall', '-Wextra', '-Werror', '-pthread', '-I' + str(HOST),
                    str(source), '-o', str(binary)], check=True, timeout=30)
    subprocess.run([str(binary)], check=True, timeout=10)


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


def stage_consumer_sources(tmp_path):
    project=tmp_path/'project'
    runtime=project/'upstream/runtime'
    # Keep the fixture's actual dependency graph current. It exercises the
    # receipt author; compiler and Win32 execution remain controlled endpoints.
    for directory in ('native','upstream/runtime/host','upstream/runtime/runtime/include',
                      'upstream/runtime/runtime/src','upstream/runtime/engine/include'):
        shutil.copytree(ROOT/directory,project/directory)
    for relative in (EE_CONSUMER,WIN32_CONSUMER,Path('tests/ee_hotload.cpp'),
                     Path('tests/ee_hotload_stubs.cpp'),Path('tests/ee_pending_gcc.hpp'),
                     Path('tests/desktop_input_win32.cpp')):
        target=project/relative;target.parent.mkdir(parents=True,exist_ok=True)
        target.write_bytes((ROOT/relative).read_bytes())
    return project,runtime


def test_actual_ee_receipt_tracks_inputs_and_refuses_missing_dependency(tmp_path):
    from types import SimpleNamespace
    import pytest
    consumer=load_consumer(EE_CONSUMER)
    project,runtime=stage_consumer_sources(tmp_path)
    out=tmp_path/'out';out.mkdir()
    with patch.object(consumer,'__file__',str(project/EE_CONSUMER)), patch.dict(os.environ,{'AT1_RUNTIME':str(runtime),'CXX':'fake-cxx'},clear=True), patch.object(consumer.subprocess,'run',return_value=SimpleNamespace(returncode=0,stdout='hot-load cache: 0 failed',stderr='')) as run:
        for relative in ('host/native_input_protocol.hpp','runtime/include/native_input_geometry.hpp'):
            dependency=runtime/relative
            consumer.test_ee_hotload(out)
            before=json.loads((out/'ee-hotload.json').read_text())
            original=dependency.read_bytes()
            dependency.write_bytes(original+b'\n// changed source input\n')
            consumer.test_ee_hotload(out)
            changed=json.loads((out/'ee-hotload.json').read_text())
            assert changed['sources'][str(dependency)]==hashlib.sha256(dependency.read_bytes()).hexdigest()
            assert changed['sources']!=before['sources']
            dependency.unlink();run.reset_mock()
            with pytest.raises(FileNotFoundError):consumer.test_ee_hotload(out)
            run.assert_not_called()
            dependency.write_bytes(original)


def check_win32_receipt_dependencies(tmp_path, dependencies):
    from types import SimpleNamespace
    import pytest
    consumer=load_consumer(WIN32_CONSUMER)
    project,runtime=stage_consumer_sources(tmp_path)
    sdk=tmp_path/'sdk'
    for dependency in ('llvm-mingw/llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe',
                       'ps2-native-deps/windows-x64/sdl2/include/SDL2/SDL.h',
                       'ps2-native-deps/windows-x64/sdl2/bin/SDL2.dll'):
        endpoint=sdk/dependency
        endpoint.parent.mkdir(parents=True,exist_ok=True)
        endpoint.write_bytes(b'fixture SDK endpoint')
    out=tmp_path/'out';out.mkdir();(out/'desktop-input.exe').write_bytes(b'fixture executable endpoint')
    environment={'AGENT_OUT_DIR':str(out),'AGENT_RUN_DIR':str(out)}
    with patch.object(consumer,'__file__',str(project/WIN32_CONSUMER)), patch.dict(os.environ,environment,clear=True), patch.object(sys,'argv',[WIN32_CONSUMER.name,'--runtime',str(runtime),'--sdk-root',str(sdk)]), patch.object(consumer,'winpath',side_effect=str), patch.object(consumer.subprocess,'run',return_value=SimpleNamespace(returncode=0,stdout='',stderr='')) as run:
        for relative in dependencies:
            dependency=runtime/relative
            assert consumer.main()==0
            before=json.loads((out/'desktop-input-receipt.json').read_text())
            assert before['status']=='passed'
            original=dependency.read_bytes()
            dependency.write_bytes(original+b'\n// changed source input\n')
            assert consumer.main()==0
            changed=json.loads((out/'desktop-input-receipt.json').read_text())
            assert changed['sources'][str(dependency)]==hashlib.sha256(dependency.read_bytes()).hexdigest()
            assert changed['sources']!=before['sources']
            dependency.unlink();run.reset_mock()
            with pytest.raises(FileNotFoundError):consumer.main()
            run.assert_not_called()
            dependency.write_bytes(original)


def test_actual_win32_receipt_tracks_protocol_inputs(tmp_path):
    check_win32_receipt_dependencies(tmp_path,('host/native_input_protocol.hpp','runtime/include/native_input_geometry.hpp'))
