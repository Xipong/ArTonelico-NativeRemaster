"""Actual DMA/GIF lifecycle bodies with owned-byte-copy queue and GPU boundary."""
from pathlib import Path
import os
import subprocess
import tempfile
ROOT=Path(__file__).resolve().parents[1]
RT=ROOT/'upstream/runtime/runtime'

def production_transport_source():
    """Keep the actual DMA/GIF owners shared by caption and HUD regressions."""
    from test_gpu_present_ack import scope
    gif=(RT/'src/gs/gif.cpp').read_text()
    pieces=[scope(gif,'struct Path {')+';',
        'Path g_paths[4],g_scan[4]; std::uint64_t g_tags[4][4]{},g_last_tag[4][2]{}; int g_missing[4]{},g_runaway[4]{};',
        'constexpr int kEndPacket=0x100; unsigned g_stat=0; void note(int&,int,unsigned,char,unsigned){} bool exists(unsigned){return true;}',
        'template<typename Sink>\n'+scope(gif,'void walk(Path &p,'),
        'namespace hse=at1_scene_capture::hse_gif; namespace q38=q38_source;',
        scope(gif,'struct GsSink {')+';', scope(gif,'struct HseSink : GsSink {')+';',
        scope(gif,'void render_hse('), scope(gif,'struct Q38Sink : GsSink {')+';',scope(gif,'void render_q38('),
        scope(gif,'struct AtlasSink : GsSink {')+';',
        scope(gif,'struct SideAtlasSink : GsSink {')+';',
        scope(gif,'void scan(Path &p,'),scope(gif,'struct Held {')+' g_held;',
        scope(gif,'bool hold_here() {'),scope(gif,'void out(int path,'),scope(gif,'[[gnu::noinline]] void out_range('),
        scope(gif,'void out_q38('),scope(gif,'std::uint32_t packet_length('),scope(gif,'void release(bool only_one)'),
        scope(gif,'bool native_ui_transfer_ready() {'),scope(gif,'bool native_ui_render_ready() {'),
        scope(gif,'bool authored_path3_boundary() {'),
        scope(gif,'void drop_held() {'),scope(gif,'void reset_scan() {'),
        scope(gif,'void reset() {'),scope(gif,'void render_reset() {'),scope(gif,'void render(int path,'),
        scope(gif,'static void post_native('),scope(gif,'static void transfer_native_impl('),
        scope(gif,'void transfer_native('),scope(gif,'void transfer_native_queued('),scope(gif,'bool native_packet_render_ready(bool sprite) {'),
        scope(gif,'void render_native('),scope(gif,'void render_native_queued('),scope(gif,'void transfer_scene('),scope(gif,'void render_scene('),
        scope(gif,'static void atlas_account_held('),scope(gif,'void transfer_atlas('),
        scope(gif,'void transfer_atlas_queued('),scope(gif,'void render_atlas('),scope(gif,'void render_atlas_queued('),
        scope(gif,'bool publish_side_only('),scope(gif,'void transfer_side_only_queued('),
        scope(gif,'void render_side_only_queued('),
        scope(gif,'static void transfer_impl('),scope(gif,'void transfer(int path,'),scope(gif,'void transfer_hse('),
        scope(gif,'void transfer_q38('),scope(gif,'static bool q38_trailer('),scope(gif,'static unsigned trailer_count('),scope(gif,'std::uint32_t stream_bytes('),
        scope(gif,'[[gnu::noinline]] static void handle_trailer('),scope(gif,'void transfer_queued('),scope(gif,'void render_queued('),
        scope(gif,'void set_path3_masked(')]
    gs=(RT/'src/gs/gs.cpp').read_text()
    queue=(RT/'src/gs/queue.cpp').read_text()
    system=(RT/'src/system.cpp').read_text()
    source=(ROOT/'tests/native_packet_transport_cpu.cpp').read_text()
    # No pending battle-author records in this generic transport fixture.
    source=('#include "at1_encounter_hud_qa.hpp"\n#include "at1_battle_particle_ingress.hpp"\n'
            '#include "gs/battle_particle_ordered.hpp"\n#include "at1_new_game_transition.hpp"\n'
            'namespace ps2::gs::at1_new_game_transition {\n'
            'void render_capture_setup(const std::uint8_t*,std::uint32_t,const ReadbackSlice&){std::abort();}\n}\n'
            'namespace ps2::vif {\n'
            'void transfer_capture_setup(const std::uint8_t*,const gs::at1_new_game_transition::ReadbackSlice&){std::abort();}\n}\n'
            'namespace ps2::at1_battle_particle_ingress {\n'
            'bool deliver_ordered(std::uint32_t,std::span<const std::uint8_t>,DeliverLegacy){return false;}\n'
            'void retire_transfer(std::uint32_t,std::size_t) noexcept {}\n}\n'
            +source.replace('/* ACTUAL_GIF */','\n'.join(pieces)))
    source=source.replace('/* ACTUAL_SPRITE_RETIRE */',scope(gs,'void retire_native_sprite(const at1::native_ui::Canvas &canvas) {'))
    source=source.replace('/* ACTUAL_CONSUME */',scope(gs,'bool consume_native_packet('))
    source=source.replace('/* ACTUAL_QMAP_READY */',scope(gs,'bool qmap_side_only_ready() {'))
    source=source.replace('/* ACTUAL_SOURCE_GRAPHICS_SUBMISSION */',scope(queue,'void source_graphics_submission() noexcept {'))
    source=source.replace('/* ACTUAL_GRAPHICS_SUBMISSION */',scope(queue,'static bool graphics_submission('))
    source=source.replace('/* ACTUAL_QUEUE_TYPES */',scope((RT/'src/gs/queue.hpp').read_text(),'enum Type : std::uint32_t {')+';')
    for owner, code, arm in (('VU',system,'case gs::queue::kGifNative: {'),
                             ('GS',gs,'case queue::kGifNative: {')):
        body=scope(code,arm).split('{',1)[1].rsplit('break;',1)[0]
        source=source.replace(f'/* ACTUAL_{owner}_READER */',body)
    source=source.replace('/* ACTUAL_DMA */',scope((RT/'src/dmac.cpp').read_text(),'void deliver(int ch,'))
    return source

def test_native_packet_transport():
    for name in ('at1_native_packets.hpp','at1_hud_packets.hpp','at1_caption_transport.hpp'):
        assert (ROOT/'native'/name).read_bytes()==(RT/'include'/name).read_bytes()
    source=production_transport_source()
    with tempfile.TemporaryDirectory() as tmp:
        tmp=Path(tmp);(tmp/'test.cpp').write_text(source)
        p=subprocess.run(['g++','-std=c++20','-DPS2_GPU','-O1','-g','-Wall','-Wextra','-Werror',
            '-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie',
            '-I'+str(ROOT/'native'),'-I'+str(RT/'include'),'-I'+str(RT/'src'),str(tmp/'test.cpp'),'-o',str(tmp/'test')],
            capture_output=True,text=True,timeout=90)
        assert p.returncode==0,p.stdout+p.stderr
        p=subprocess.run([str(tmp/'test')],capture_output=True,text=True,timeout=60,
                         env=dict(os.environ,ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
        assert p.returncode==0,p.stdout+p.stderr
        reasons=[line.split("reason=",1)[1].split()[0] for line in p.stderr.splitlines()
                 if "scratch caption fallback reason=" in line]
        assert "gpu-refused" in reasons,p.stderr
        assert len(reasons)==len(set(reasons)),"repeated fallback log flood"
        print(p.stdout)
if __name__=='__main__':test_native_packet_transport()
