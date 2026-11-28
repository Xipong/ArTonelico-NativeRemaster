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
        between(micro, 'struct Candidate {', 'struct Vu0Entry {')
        .replace('std::memcmp(', 'witness_compare('),
    ]
    case = between(vif, '    case 0x4A: {', '    case 0x50: case 0x51:')
    source = tmp_path / 'vu_pages.cpp'
    source.write_text(r'''
#include "ps2/vu_ops.hpp"
#include <array>
#include <cassert>
#include <memory>
using namespace ps2::vu;
namespace vu {
std::size_t witness_bytes;
int witness_compare(const void *a, const void *b, std::size_t size) {
    witness_bytes += size;
    return std::memcmp(a,b,size);
}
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
// Both VU lookup owners select an AOT candidate with these production helpers.
void test_candidates() {
    using namespace vu;
    struct Entry {
        std::vector<Candidate> candidates;
        std::uint32_t next=0, selected=UINT32_MAX;
    };
    for (int unit=0; unit<2; ++unit) {
        Entry e;
        std::uint8_t *code=unit ? g_vu1_code : g_vu0_code;
        const unsigned size=unit ? 16384u : 4096u;
        const unsigned last=1u << ((size-1)/512);
        std::memset(code,0,size);
        code[size-121]=0x40; // E, then one delay pair
        const auto remember=[&] {
            const auto pcs=reachable(code,size-1,0);
            auto c=make_candidate(pcs,code);
            const auto key=c.key=program_key(code,pcs,0);
            remember_candidate<4>(e,std::move(c));
            return key;
        };
        const auto original=remember();
        auto prior=g_generation[unit];
        code[size-4]=1; // outside the witness, but on a page it overlaps
        code_changed(unit,last);
        assert(candidate_matches(e.candidates[0],code));
        witness_bytes=0;
        assert(find_candidate(e,code,unit,prior)->key==original);
        assert(witness_bytes==400);
        witness_bytes=0;
        assert(find_candidate(e,code,unit,0)->key==original); // registration/blacklist refresh
        assert(witness_bytes==size-112);

        prior=g_generation[unit];
        code[size-120]=1; // alter a reachable instruction in the delay pair
        code_changed(unit,last);
        assert(!find_candidate(e,code,unit,prior));
        const auto changed=remember();
        assert(changed!=original);
        prior=g_generation[unit];
        code[size-120]=0;
        code_changed(unit,UINT32_MAX); // restored state must compare all bytes
        assert(find_candidate(e,code,unit,prior)->key==original);
        assert(e.selected==0);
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
    test_candidates();
}
''')
    binary = tmp_path / 'vu_pages'
    compiler = shlex.split(os.environ.get('CXX', 'clang++'))
    subprocess.run([*compiler, '-std=c++20', '-O2',
                    '-I' + str(RUNTIME / 'include'), str(source), '-o', str(binary)],
                   check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=30)
