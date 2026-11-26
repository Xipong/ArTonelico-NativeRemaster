"""Dense Qmap side lists through the actual DMA/GIF and both byte queues."""
import os
import subprocess

from test_gpu_present_ack import scope
from test_native_packet_transport import ROOT, RT, production_transport_source


def test_qmap_side_transport(tmp_path):
    cpu = production_transport_source()
    gs = (RT / 'src/gs/gs.cpp').read_text()
    system = (RT / 'src/system.cpp').read_text()
    needle = 'else if(item.type==ps2::gs::queue::kGifScene)'
    assert cpu.count(needle) == 1
    for kind in ('kGifAtlas', 'kQmapSides'):
        readers = [scope(code, arm).split('{', 1)[1].rsplit('}', 1)[0].rsplit('break;', 1)[0]
                   for code, arm in ((system, f'case gs::queue::{kind}: {{'),
                                     (gs, f'case queue::{kind}: {{'))]
        cpu = cpu.replace(needle,
            f'else if(item.type==ps2::gs::queue::{kind}){{ using namespace ps2; '
            'const struct {unsigned arg0,arg1,bytes;} h{item.arg0,item.arg1,unsigned(item.bytes.size())};'
            'const auto *payload=item.bytes.data();if(vu){' + readers[0] + '}else{' + readers[1] + '}}' + needle)
    # This fixture reuses the transport helpers without their caption main.
    for sig in ('std::array<std::uint8_t,80> packet(', 'void stage(unsigned offset,',
                'std::vector<std::pair<unsigned,std::uint64_t>> expected('):
        cpu = cpu.replace(sig, '[[maybe_unused]] ' + sig)
    fixture = (ROOT / 'tests/qmap_side_transport_cpu.inc').read_text()
    unit = tmp_path / 'qmap-side.cpp'
    unit.write_text('#define AT1_PACKET_TRANSPORT_HELPERS_ONLY\n' + cpu + '\n' + fixture)
    exe = tmp_path / 'qmap-side'
    p = subprocess.run(['g++', '-std=c++20', '-DPS2_GPU', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                        '-I' + str(ROOT / 'native'), '-I' + str(RT / 'include'), '-I' + str(RT / 'src'),
                        str(unit), '-o', str(exe)], capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, p.stdout + p.stderr
    p = subprocess.run([str(exe)], capture_output=True, text=True, timeout=60,
                       env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert p.returncode == 0, p.stdout + p.stderr
    print(p.stdout)


def test_qmap_side_ring(tmp_path):
    """Exercise the actual byte ring, including its C malloc spill path."""
    exe = tmp_path / 'qmap-side-ring'
    p = subprocess.run(['g++', '-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                        '-I' + str(RT / 'include'), '-I' + str(RT / 'src'),
                        str(ROOT / 'tests/qmap_side_ring_cpu.cpp'), str(RT / 'src/gs/queue.cpp'),
                        '-pthread', '-Wl,--wrap=malloc', '-Wl,--wrap=free', '-o', str(exe)],
                       capture_output=True, text=True, timeout=90)
    assert p.returncode == 0, p.stdout + p.stderr
    p = subprocess.run([str(exe)], capture_output=True, text=True, timeout=15,
                       env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))
    assert p.returncode == 0, p.stdout + p.stderr
    print(p.stdout)
