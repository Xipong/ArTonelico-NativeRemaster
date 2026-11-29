"""Execute the actual Win32 receipt path, not its compiler or executable."""
from pathlib import Path
import hashlib,importlib.util,json,os,sys
from types import SimpleNamespace
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[2]
HOST=ROOT/'upstream/runtime/host'

def test_actual_win32_action_dependencies(tmp_path):
    spec=importlib.util.spec_from_file_location('action_receipt',ROOT/'tests/run_desktop_input.py')
    consumer=importlib.util.module_from_spec(spec);spec.loader.exec_module(consumer)
    for current in (False,True):
        base=tmp_path/str(current);project=base/'project';runtime=project/'upstream/runtime'
        for name in ('window.cpp','keymap.cpp','keymap.hpp','native_snapshot.hpp','at1_host_input.hpp','at1_cursor.hpp'):
            p=runtime/'host'/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('// receipt source fixture\n')
        for name in ('desktop_pointer.hpp','native_input_protocol.hpp'):(runtime/'host'/name).write_bytes((HOST/name).read_bytes())
        (runtime/'host/desktop_input.hpp').write_bytes((HOST/'desktop_input.hpp').read_bytes() if current else (ROOT/'tests/input/native_action_legacy_host.hpp').read_bytes())
        (runtime/'host/native_input_coordinates.hpp').write_bytes((HOST/'native_input_coordinates.hpp').read_bytes())
        (runtime/'host/native_button_state.hpp').write_bytes((HOST/'native_button_state.hpp').read_bytes())
        geometry=runtime/'runtime/include/native_input_geometry.hpp'
        geometry.parent.mkdir(parents=True)
        geometry.write_bytes((ROOT/'upstream/runtime/runtime/include/native_input_geometry.hpp').read_bytes())
        if current:
            for name in ('native_action_state.hpp','source_pad_projection.hpp','sdl_input_events.hpp'):(runtime/'host'/name).write_bytes((HOST/name).read_bytes())
        (project/'tests').mkdir();(project/'tests/run_desktop_input.py').write_bytes((ROOT/'tests/run_desktop_input.py').read_bytes());(project/'tests/desktop_input_win32.cpp').write_text('// no executable compilation in this metadata test\n')
        (project/'native').mkdir();(project/'native/at1_input_prompts.hpp').write_text('// receipt fixture\n')
        queue_dependencies=(runtime/'host/input_dispatcher.hpp',project/'native/at1_input_events.hpp')
        window_dependencies=tuple(project/'native'/name for name in
                                  ('at1_window_ui.hpp','at1_native_ui.hpp','at1_ui_coordinates.hpp'))
        if current:
            (runtime/'host/window.cpp').write_text('#include "input_dispatcher.hpp"\n')
            for path in queue_dependencies:
                path.parent.mkdir(parents=True,exist_ok=True)
                source=HOST/path.name if path.name=='input_dispatcher.hpp' else ROOT/'native'/path.name
                path.write_bytes(source.read_bytes())
            for path in window_dependencies:
                path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes((ROOT/'native'/path.name).read_bytes())
        sdk=base/'sdk';sdl=sdk/'ps2-native-deps/windows-x64/sdl2/bin';sdl.mkdir(parents=True);(sdl/'SDL2.dll').write_bytes(b'not-executable')
        out=base/'out';out.mkdir();(out/'desktop-input.exe').write_bytes(b'not-executable')
        with patch.object(consumer,'__file__',str(project/'tests/run_desktop_input.py')),patch.dict(os.environ,{'AGENT_OUT_DIR':str(out),'AGENT_RUN_DIR':str(out)},clear=True),patch.object(sys,'argv',['run_desktop_input.py','--runtime',str(runtime),'--sdk-root',str(sdk)]),patch.object(consumer,'winpath',side_effect=str),patch.object(consumer.subprocess,'run',return_value=SimpleNamespace(returncode=0,stdout='',stderr='')) as run:
            assert consumer.main()==0
            receipt=json.loads((out/'desktop-input-receipt.json').read_text())
            assert str(runtime/'host/native_input_protocol.hpp') in receipt['sources']
            assert str(runtime/'host/native_input_coordinates.hpp') in receipt['sources']
            assert str(runtime/'host/native_button_state.hpp') in receipt['sources']
            assert receipt['sources'][str(geometry)]==hashlib.sha256(geometry.read_bytes()).hexdigest()
            for header in ('native_action_state.hpp','source_pad_projection.hpp','sdl_input_events.hpp'):
                key=str(runtime/'host'/header)
                assert (key in receipt['sources'])==current
                if current:assert receipt['sources'][key]==hashlib.sha256((runtime/'host'/header).read_bytes()).hexdigest()
            for path in (*queue_dependencies,*window_dependencies):
                assert (str(path) in receipt['sources'])==current
                if current:assert receipt['sources'][str(path)]==hashlib.sha256(path.read_bytes()).hexdigest()
            assert len(run.call_args_list)==3
            import pytest
            body=geometry.read_bytes();geometry.unlink()
            with pytest.raises(FileNotFoundError):consumer.main()
            assert len(run.call_args_list)==3
            geometry.write_bytes(body)
            if current:
                for header in ('native_action_state.hpp','source_pad_projection.hpp','sdl_input_events.hpp'):
                    path=runtime/'host'/header;body=path.read_bytes();path.unlink()
                    with pytest.raises(FileNotFoundError):consumer.main()
                    assert len(run.call_args_list)==3
                    path.write_bytes(body)
                for path in (*queue_dependencies,*window_dependencies):
                    body=path.read_bytes();path.unlink()
                    with pytest.raises(FileNotFoundError):consumer.main()
                    assert len(run.call_args_list)==3
                    path.write_bytes(body)


def test_real_source_producer_and_package_header_closure(tmp_path):
    import shutil,subprocess,pytest
    if not shutil.which('git'):
        pytest.skip('Git required for real source producer boundary')
    spec=importlib.util.spec_from_file_location('action_package_port',ROOT/'tools/package_port.py')
    package=importlib.util.module_from_spec(spec);spec.loader.exec_module(package)
    builder=package.build_helper();source=builder.source_tree_binding()
    common=('keymap.hpp','desktop_pointer.hpp','native_input_protocol.hpp',
            'native_input_coordinates.hpp','native_button_state.hpp')
    additions=('native_action_state.hpp','source_pad_projection.hpp','sdl_input_events.hpp','input_dispatcher.hpp')
    for current in (False,True):
        root=tmp_path/str(current)/'runtime';(root/'host').mkdir(parents=True)
        for name in (*common,*(additions if current else ())):
            shutil.copyfile(HOST/name,root/'host'/name)
        (root/'host/desktop_input.hpp').write_bytes((HOST/'desktop_input.hpp').read_bytes() if current else (ROOT/'tests/input/native_action_legacy_host.hpp').read_bytes())
        # All Git operations are local to this disposable invented source tree.
        # No compiler, external repository, game data or user configuration runs.
        def git(*args):
            return subprocess.run(['git','-C',str(root),*args],check=True,capture_output=True,timeout=10)
        git('init','-q');git('add','host')
        git('-c','user.name=Input Fixture','-c','user.email=input-fixture@example.invalid','-c','commit.gpgsign=false','commit','-qm','invented source fixture')
        snapshot=source.capture(root);binding=root.parent/'source-binding.json'
        binding.write_text(json.dumps(snapshot))
        identity=builder.source_identity(root,binding)
        names={'host/'+n for n in (*common,'desktop_input.hpp',*(additions if current else ()))}
        assert set(identity['source_files'])==names
        payload=package.Payload();package.add_source_tree(payload,root,identity,'upstream/runtime')
        assert set(payload.files)=={'upstream/runtime/'+n for n in names}
        for name in names:
            assert identity['source_files'][name]==package.digest(root/name)
            assert payload.inventory['upstream/runtime/'+name]==package.binding(root/name)
        if current:
            for name in additions:
                path=root/'host'/name;body=path.read_bytes()
                path.write_bytes(body+b'// drift\n')
                with pytest.raises(ValueError):builder.source_identity(root,binding)
                path.write_bytes(body);path.unlink()
                with pytest.raises(ValueError):builder.source_identity(root,binding)
                path.write_bytes(body)
            assert builder.source_identity(root,binding)==identity
