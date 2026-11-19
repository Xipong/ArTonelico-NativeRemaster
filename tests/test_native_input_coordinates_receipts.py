"""Execute the actual Win32 receipt path, not its compiler or executable."""
from pathlib import Path
import hashlib,importlib.util,json,os,sys
from types import SimpleNamespace
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[1]
HOST=ROOT/'upstream/runtime/host'

def test_actual_win32_coordinate_dependency(tmp_path):
    spec=importlib.util.spec_from_file_location('coordinate_receipt',ROOT/'tests/run_desktop_input.py')
    consumer=importlib.util.module_from_spec(spec);spec.loader.exec_module(consumer)
    for current in (False,True):
        base=tmp_path/str(current);project=base/'project';runtime=project/'upstream/runtime'
        for name in ('window.cpp','keymap.cpp','keymap.hpp','native_snapshot.hpp','at1_host_input.hpp','at1_cursor.hpp'):
            p=runtime/'host'/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_text('// receipt source fixture\n')
        for name in ('desktop_pointer.hpp','native_input_protocol.hpp'):(runtime/'host'/name).write_bytes((HOST/name).read_bytes())
        if not current:
            path=runtime/'host/desktop_pointer.hpp'
            path.write_text(path.read_text().replace('#include "native_input_coordinates.hpp"\n',''))
        (runtime/'host/desktop_input.hpp').write_bytes((HOST/'desktop_input.hpp').read_bytes() if current else b'// prior self-contained coordinate mapping\n')
        if current:(runtime/'host/native_input_coordinates.hpp').write_bytes((HOST/'native_input_coordinates.hpp').read_bytes())
        (project/'tests').mkdir();(project/'tests/run_desktop_input.py').write_bytes((ROOT/'tests/run_desktop_input.py').read_bytes());(project/'tests/desktop_input_win32.cpp').write_text('// no executable compilation in this metadata test\n')
        (project/'native').mkdir();(project/'native/at1_input_prompts.hpp').write_text('// receipt fixture\n')
        if current:
            for name in ('native_button_state.hpp','native_action_state.hpp','source_pad_projection.hpp','sdl_input_events.hpp'):
                (runtime/'host'/name).write_bytes((HOST/name).read_bytes())
            for name in ('at1_window_ui.hpp','at1_native_ui.hpp','at1_ui_coordinates.hpp'):
                for target in (project/'native'/name,runtime/'runtime/include'/name):
                    target.parent.mkdir(parents=True,exist_ok=True);target.write_bytes((ROOT/'native'/name).read_bytes())
        sdk=base/'sdk';sdl=sdk/'ps2-native-deps/windows-x64/sdl2/bin';sdl.mkdir(parents=True);(sdl/'SDL2.dll').write_bytes(b'not-executable')
        out=base/'out';out.mkdir();(out/'desktop-input.exe').write_bytes(b'not-executable')
        with patch.object(consumer,'__file__',str(project/'tests/run_desktop_input.py')),patch.dict(os.environ,{'AGENT_OUT_DIR':str(out),'AGENT_RUN_DIR':str(out)},clear=True),patch.object(sys,'argv',['run_desktop_input.py','--runtime',str(runtime),'--sdk-root',str(sdk)]),patch.object(consumer,'winpath',side_effect=str),patch.object(consumer.subprocess,'run',return_value=SimpleNamespace(returncode=0,stdout='',stderr='')) as run:
            assert consumer.main()==0
            receipt=json.loads((out/'desktop-input-receipt.json').read_text())
            assert str(runtime/'host/native_input_protocol.hpp') in receipt['sources']
            key=str(runtime/'host/native_input_coordinates.hpp')
            assert (key in receipt['sources'])==current
            if current:assert receipt['sources'][key]==hashlib.sha256((runtime/'host/native_input_coordinates.hpp').read_bytes()).hexdigest()
            assert len(run.call_args_list)==3
            if current:
                import pytest
                (runtime/'host/native_input_coordinates.hpp').unlink()
                with pytest.raises(FileNotFoundError):consumer.main()
                assert len(run.call_args_list)==3
