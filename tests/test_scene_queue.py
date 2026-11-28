from pathlib import Path
import os
import subprocess
from run_isolated_replay_linux import scope
ROOT=Path(__file__).resolve().parents[1]


def test_scene_queue_actual_owners(tmp_path):
    runtime=ROOT/'upstream/runtime/runtime'
    gif=(runtime/'src/gs/gif.cpp').read_text()
    gs=(runtime/'src/gs/gs.cpp').read_text()
    source=(ROOT/'tests/scene_queue_cpu.cpp').read_text()
    source=source.replace('/* ACTUAL_GS */','\n'.join(scope(gs,sig) for sig in ('static bool try_source_geometry(', 'void kick(bool draw)','void vertex(', 'void packed_one(', 'void write_packed_run(')))
    source=source.replace('/* ACTUAL_WALK */',scope(gif,'struct Path {')+';\ntemplate<typename Sink>\n'+scope(gif,'void walk(Path &p,'))
    source=source.replace('/* ACTUAL_TAG */',scope(gif,'void scene_tag('))
    source=source.replace('/* ACTUAL_NATIVE_PACKET */',scope(gif,'unsigned native_packet(const std::uint8_t *data,'))
    source=source.replace('/* ACTUAL_RUN */',scope(gif,'void packed_run(').replace('at1_scene_provenance::','::p::'))
    source=source.replace('/* ACTUAL_TRANSPORT */','\n'.join(scope(gif,sig) for sig in ('bool hold_here()', 'bool native_ui_render_ready()', 'void transfer_scene(', 'void render_scene(')))
    unit=tmp_path/'queue.cpp';unit.write_text(source);binary=tmp_path/'queue'
    command=['g++','-std=c++20','-DPS2_GPU','-O1','-g','-Wall','-Wextra','-Werror','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(runtime/'include'),'-I'+str(ROOT/'native'),'-I'+str(runtime/'src'),str(unit),str(runtime/'src/gs/queue.cpp'),'-pthread','-o',str(binary)]
    build=subprocess.run(command,text=True,capture_output=True);assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([str(binary)],text=True,capture_output=True,env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'));assert run.returncode==0,run.stdout+run.stderr
    census=[line for line in run.stderr.splitlines() if line.startswith('[at1-motion-ingress]')]
    assert census==['[at1-motion-ingress] owner=gs tick=24 seal=25 actor_sprite.stock=8 actor_sprite.marked=6 '
                    'actor_sprite.split=6 actor_sprite.decoded=2 actor_sprite.kick=2 actor_sprite.matched=2 actor_sprite.admitted=1']
    print(run.stdout)


def test_scene_queue_wiring():
    runtime=ROOT/'upstream/runtime/runtime'
    for file,call in [('src/system.cpp','transfer_scene'),('src/gs/gs.cpp','render_scene')]:
        source=(runtime/file).read_text()
        start=source.index('kGifScene: {')
        branch=source[start:source.index('break;',start)]
        assert 'h.bytes==sizeof(at1_scene_provenance::Message)' in branch
        assert 'gif::'+call+'(m)' in branch
    for file in ('src/dmac.cpp','src/system.cpp'):
        assert 'at1_scene_capture::retire_for_guest_reset();' in (runtime/file).read_text()
    assert 'at1_scene_provenance::invalidate();' in scope((ROOT/'native/at1_scene_capture.hpp').read_text(), 'inline void retire_for_guest_reset()')
    gif=(runtime/'src/gs/gif.cpp').read_text()
    transfer=scope(gif,'void transfer_scene(')
    assert '!native_ui_transfer_ready()' in transfer
    render=scope(gif,'void render_scene(')
    assert '!native_ui_render_ready()' in render and '!at1_scene_provenance::render_begin(m)' in render
