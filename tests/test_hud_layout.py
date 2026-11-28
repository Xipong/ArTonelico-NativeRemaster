"""Generated HUD placement reaches real authored/packet consumers and GPU ABI."""
import importlib.util
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys

ROOT=Path(__file__).resolve().parents[1]


def authoring_module():
    spec=importlib.util.spec_from_file_location('hud_layout_authoring',ROOT/'tools/ui_layout.py')
    authoring=importlib.util.module_from_spec(spec)
    sys.modules[spec.name]=authoring
    spec.loader.exec_module(authoring)
    return authoring


def edited_document(authoring):
    document=authoring.load(ROOT/'config/ui-layout.json')
    document['placements']['field.encounter'].update(anchor='left',offset_x=-18,offset_y=-12)
    document['placements']['dialogue.advance'].update(anchor='center',offset_x=27,offset_y=-6)
    return document


def copy_headers(tmp_path):
    includes=tmp_path/'native'
    includes.mkdir()
    # Quoted includes resolve beside each production header. Isolate only
    # source headers, then compile both generated profiles through those exact
    # consumers without modifying the checkout or weakening source guards.
    for directory in (ROOT/'upstream/runtime/runtime/include', ROOT/'native'):
        for header in directory.glob('*.hpp'):
            shutil.copy2(header,includes/header.name)
    return includes


def test_edited_hud_layout_consumers(tmp_path):
    authoring=authoring_module()
    includes=copy_headers(tmp_path)
    for edited in (False,True):
        document=edited_document(authoring) if edited else authoring.load(ROOT/'config/ui-layout.json')
        (includes/'at1_ui_layout_data.hpp').write_text(authoring.render_header(document),encoding='utf-8')
        binary=tmp_path/('edited-layout' if edited else 'default-layout')
        command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
                 '-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                 '-fno-sanitize-recover=all','-no-pie','-I'+str(includes),
                 '-I'+str(ROOT/'upstream/runtime/runtime/include'),
                 str(ROOT/'tests/hud_layout_cpu.cpp'),'-o',str(binary)]
        built=subprocess.run(command,text=True,capture_output=True,timeout=120)
        assert built.returncode==0,built.stdout+built.stderr
        result=subprocess.run([str(binary),*(['edited'] if edited else [])],text=True,capture_output=True,
                              timeout=30,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
        assert result.returncode==0,result.stdout+result.stderr
        assert 'HUD_LAYOUT PASS' in result.stdout
        print(result.stdout.strip())


def test_edited_artwork_and_caption_render_consumers(tmp_path):
    from test_native_hud_gpu import prepare_dependencies

    authoring=authoring_module()
    includes=copy_headers(tmp_path)
    runtime,gpu=prepare_dependencies(ROOT,tmp_path)
    for mode in ('edited','offscreen'):
        document=edited_document(authoring)
        if mode=='offscreen':
            document['placements']['field.encounter'].update(anchor='right',offset_x=1920,offset_y=0)
            document['placements']['dialogue.advance'].update(anchor='center',offset_x=0,offset_y=1080)
        (includes/'at1_ui_layout_data.hpp').write_text(authoring.render_header(document),encoding='utf-8')
        binary=tmp_path/(mode+'-render-consumers')
        command=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-g',
                 '-Wall','-Wextra','-Werror','-Wno-unused-function','-pthread','-ffp-contract=off',
                 '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
                 *('-I'+str(path) for path in (tmp_path,includes,gpu,runtime/'include',runtime/'src')),
                 str(ROOT/'tests/native_hud_gpu_cpu.cpp'),str(gpu/'at1_hd_textures.cpp'),'-o',str(binary)]
        built=subprocess.run(command,text=True,capture_output=True,timeout=180)
        assert built.returncode==0,built.stdout+built.stderr
        result=subprocess.run([str(binary),mode+'-layout'],text=True,capture_output=True,timeout=90,
                              env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0:halt_on_error=1'})
        assert result.returncode==0,result.stdout+result.stderr
        assert 'NATIVE_HUD_'+mode.upper()+'_LAYOUT PASS' in result.stdout
        print(result.stdout.strip())


def test_hud_layout_source_ownership():
    for name in ('at1_hud_layout.hpp','at1_hud_canvas.hpp','at1_ui_canvas.hpp'):
        assert (ROOT/'native'/name).is_file()
        assert not (ROOT/'upstream/runtime/runtime/include'/name).exists()
    assert (ROOT/'native/at1_window_ui.hpp').read_bytes()==(ROOT/'upstream/runtime/runtime/include/at1_window_ui.hpp').read_bytes()
