"""Exercise VIF MPG mutations and VU hazard rescans without a game or GPU."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]
RUNTIME = ROOT / 'upstream/runtime/runtime'
SRC = RUNTIME / 'src'


def test_mpg_dirty_pages_and_flag_certificate(tmp_path):
    micro = (SRC / 'vu_micro.cpp').read_text()
    vif = (SRC / 'vif.cpp').read_text()
    header = (SRC / 'vu_micro.hpp').read_text()

    def between(text, start, end):
        return text[text.index(start):text.index(end, text.index(start))]

    sources = [
        between(micro, 'std::uint64_t g_generation', 'std::uint32_t g_top ='),
        between(micro, 'bool g_flags_used[2]', 'Decoded decode_upper'),
        between(micro, 'enum Hazards :', '\nvoid commit('),
        between(micro, 'void code_changed(int unit, std::uint32_t pages)', '\nvoid register_programs'),
        between(header, 'constexpr std::uint32_t code_page_mask', '\nvoid code_changed('),
    ]
    case = between(vif, '    case 0x4A: {', '    case 0x50: case 0x51:')
    source = tmp_path / 'vu_pages.cpp'
    source.write_text(r'''
#include "ps2/vu_ops.hpp"
#include <array>
#include <cassert>
using namespace ps2::vu;
namespace vu {
''' + '\n'.join(sources) + r'''
alignas(16) std::uint8_t g_vu0_code[4096],g_vu1_code[16384];
struct Context { bool dry=false; };
void mpg(int unit,unsigned imm,unsigned num,const unsigned *data,Context c={}) {
    switch (0x4A) {
''' + case + r'''
    }
}
void resolve(unsigned unit) {
    if (g_scan[unit]) scan_flags(unit,unit?g_vu1_code:g_vu0_code);
}
}
int main() {
    using namespace vu;
    // Scoped MPG miss across 512: only the lower word in page 1 changes.
    // Page zero must keep old executable keys while page one invalidates.
    const std::array<unsigned,4> flags{0,0,0x14u<<25,0};
    mpg(0,63,2,flags.data());
    assert(g_generation[0]==2 && unchanged_code(0,1,1) && !unchanged_code(0,1,2));
    resolve(0);
    assert(g_flags_used[0] && g_clock_used[0]);
    mpg(0,63,2,flags.data());
    assert(g_generation[0]==2); // no-op upload
    // Retain an unscanned dirty page with an upper Q reader while another
    // page already proves both hazards. Removing the old flag certificate
    // must remove flags but retain the independent Q clock requirement.
    const std::array<unsigned,2> q{0,0x1c}, nop{};
    mpg(0,7*64,1,q.data());
    resolve(0);
    assert(g_flags_used[0] && g_clock_used[0]);
    mpg(0,64,1,nop.data());
    resolve(0);
    assert(!g_flags_used[0] && g_clock_used[0]);
    mpg(0,7*64,1,nop.data());
    resolve(0);
    assert(!g_flags_used[0] && !g_clock_used[0]);
    // A VU1 transfer spanning last page -> first page, with a change only
    // in the wrapped second pair. No false invalidation at the tail page.
    mpg(1,2047,2,flags.data());
    assert(g_generation[1]==2 && unchanged_code(1,1,1u<<31) && !unchanged_code(1,1,1));
    resolve(1);
    assert(g_flags_used[1] && g_clock_used[1]);
    std::memset(g_vu1_code,0,sizeof g_vu1_code);
    code_changed(1,UINT32_MAX);
    resolve(1);
    assert(!g_flags_used[1] && !g_clock_used[1]);
}
''')
    binary = tmp_path / 'vu_pages'
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    subprocess.run([*compiler, '-std=c++20', '-O2',
                    '-I' + str(RUNTIME / 'include'), str(source), '-o', str(binary)],
                   check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=30)
