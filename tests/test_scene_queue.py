from pathlib import Path
import os
import subprocess
from cpp_source import scope
ROOT=Path(__file__).resolve().parents[1]


def test_scene_queue_actual_owners(tmp_path):
    runtime=ROOT/'upstream/runtime/runtime'
    gif=(runtime/'src/gs/gif.cpp').read_text()
    gs=(runtime/'src/gs/gs.cpp').read_text()
    source=(ROOT/'tests/scene_queue_cpu.cpp').read_text()
    source=source.replace('/* ACTUAL_GS */','\n'.join(scope(gs,sig) for sig in ('void kick(bool draw)','void vertex(', 'void packed_one(', 'void write_packed_run(', 'bool scene_fade::render()')))
    source=source.replace('/* ACTUAL_WALK */',scope(gif,'struct Path {')+';\ntemplate<typename Sink>\n'+scope(gif,'void walk(Path &p,'))
    source=source.replace('/* ACTUAL_TAG */',scope(gif,'void scene_tag('))
    source=source.replace('/* ACTUAL_NATIVE_PACKET */',scope(gif,'unsigned native_packet(const std::uint8_t *data,'))
    source=source.replace('/* ACTUAL_RUN */',scope(gif,'void packed_run(').replace('at1_scene_provenance::','::p::'))
    source=source.replace('/* ACTUAL_TRANSPORT */','\n'.join(scope(gif,sig) for sig in ('bool hold_here()', 'bool native_ui_render_ready()', 'bool native_packet_render_ready(bool sprite)', 'void transfer_scene(', 'void render_scene(')))
    source=source.replace('/* ACTUAL_DIALOGUE */',scope(gs,'bool render_dialogue(').replace('gif::','::transport::'))
    unit=tmp_path/'queue.cpp';unit.write_text(source);binary=tmp_path/'queue'
    command=['g++','-std=c++20','-I'+str(ROOT/'upstream/runtime/engine/include'),'-DPS2_GPU','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),'-I'+str(runtime/'src'),str(unit),str(runtime/'src/gs/queue.cpp'),'-pthread','-o',str(binary)]
    build=subprocess.run(command,text=True,capture_output=True);assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([str(binary)],text=True,capture_output=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'));assert run.returncode==0,run.stdout+run.stderr
    print(run.stdout)
