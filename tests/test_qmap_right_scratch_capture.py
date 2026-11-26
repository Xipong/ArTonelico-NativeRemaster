"""Exercise the real right-panel capture with both CPU scratch aliases from D007."""
from hashlib import sha256
import os
from pathlib import Path
import struct
import subprocess
from zipfile import ZipFile

import pytest

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT.parents[1] / ('logs/agent-runs/at1-qmap-right-live-'
                             '8e2cc62d4761499bbe83acf6f5a2d48a/kept/out/evidence.zip')
SLOTS = (0x1411160, 0x14111C0, 0x14111F0)

CPU = r'''
#include "at1_qmap_atlas.hpp"
#include <cassert>
#include <fstream>

namespace ps2 {
std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
}
using namespace ps2;
namespace panel {
// Historical capture coordinates, never runtime admission constants.
constexpr unsigned descriptor=0x51d710, record=0x51b444, handle=0x08e5;
}
namespace field = at1_qmap_atlas::field_side;

struct Record {
    std::uint32_t sp, display, slot, data, bank, cursor, qwc, xlim, ylim, mask;
    std::array<std::uint8_t,48> owner, descriptor;
    std::array<std::uint8_t,20> retail;
    std::array<std::uint8_t,80> flat;
    std::array<std::uint8_t,64> xyz;
    std::array<std::uint8_t,320> material;
};
static_assert(sizeof(Record)==620);

template<class T> void put(unsigned at, T value) { std::memcpy(g_ram+at,&value,sizeof value); }
int main(int argc, char **argv) {
    assert(argc==2);
    std::ifstream file(argv[1],std::ios::binary);
    Record r;
    std::memset(g_spr,0xa5,sizeof g_spr);
    unsigned count=0;
    while (file.read(reinterpret_cast<char *>(&r),sizeof r)) {
        Cpu c{};
        c.r[29].w[0]=r.sp; c.r[17].w[0]=r.display; c.r[16].w[0]=r.data;
        for (unsigned i=0;i<4;++i) c.r[11-i].d[0]=(r.mask>>i)&1u; // cull trace packs r11,r10,r9,r8
        put(r.sp+256,r.slot); put(r.sp+280,0x15f7b0u);
        std::memcpy(g_ram+r.sp+160,r.xyz.data(),r.xyz.size());
        std::memcpy(g_ram+r.slot,r.owner.data(),r.owner.size());
        std::memcpy(g_ram+panel::descriptor,r.descriptor.data(),r.descriptor.size());
        std::memcpy(g_ram+panel::record,r.retail.data(),r.retail.size());
        std::memcpy(g_ram+r.data,r.flat.data(),r.flat.size());
        std::memcpy(g_ram+0xadeae0+panel::handle*320,r.material.data(),r.material.size());
        put(0xa77cfc,r.xlim); put(0xa77d00,r.ylim);
        put(r.display,r.cursor); put(r.display+4,r.bank); put(r.display+48,r.qwc);
        put(r.display+64,unsigned(r.bank!=kScratchpadBase));
        // This archived fixture records geometry/material, not the light
        // globals or PACKED color. Validate its geometry through the shared
        // source path with neutral shading; dynamic shading has its own oracle.
        for (unsigned i=0;i<4;++i) put(r.sp+224+4*i,128u);
        auto p=field::capture(c,true);
        assert(p && "live EE scratch bank must not be tested as main RAM");
        assert(p->display==r.display && r.qwc==265);
        constexpr std::uint64_t tex0=0x20058a0621b11000ull;
        assert(p->bank==r.bank && p->quad.offset==0x1090 && p->quad.tex0==tex0 && p->quad.context==0);
        for (unsigned i=0;i<4;++i) {
            const auto *v=r.xyz.data()+i*16;
            const auto *uv=r.flat.data()+48+i*4;
            using atlas_dma::word;
            assert(p->quad.strip[i].x16==word<unsigned>(v) && p->quad.strip[i].y16==word<unsigned>(v+4) &&
                   p->quad.strip[i].z==word<unsigned>(v+8) && p->quad.strip[i].u16==word<std::uint16_t>(uv) &&
                   p->quad.strip[i].v16==word<std::uint16_t>(uv+2));
        }
        assert(!field::capture(c,false));
        c.r[10].d[0]=1; assert(!field::capture(c,true)); c.r[10].d[0]=0;
        c.r[8].d[0]=0; assert(!field::capture(c,true)); c.r[8].d[0]=1;
        constexpr unsigned row=0xadeae0+panel::handle*320;
        put(row+32,tex0^(8ull<<20));
        const auto packed=field::capture(c,true);
        assert(packed && packed->quad.tex0==(tex0^(8ull<<20))); // packed T8 shares this UV contract
        put(row+32,tex0^(0x10ull<<20)); assert(!field::capture(c,true)); // unsupported PSM
        put(row+32,tex0); assert(field::capture(c,true));
        put(r.slot,panel::descriptor+48); assert(!field::capture(c,true));
        put(r.slot,panel::descriptor);
        put(r.display,r.cursor+1); assert(!field::capture(c,true));
        put(r.display,r.bank-16); assert(!field::capture(c,true));
        put(r.display,r.bank+8192+16); assert(!field::capture(c,true));
        put(r.display,r.cursor); assert(field::capture(c,true));
        assert(atlas_dma::word<unsigned>(g_ram+r.display)==r.cursor &&
               atlas_dma::word<unsigned>(g_ram+r.display+48)==r.qwc);
        for (const auto b:g_spr) assert(b==0xa5);
        ++count;
    }
    assert(count==6 && file.eof());
}
'''


def test_qmap_right_capture_on_both_scratch_banks(tmp_path):
    archive = Path(os.environ.get('AT1_QMAP_RIGHT_CULL_EVIDENCE', str(EVIDENCE)))
    if not archive.is_file():
        pytest.skip('exact Windows D007 cull fixture unavailable')
    assert sha256(archive.read_bytes()).hexdigest() == '11b361c45414ba8c92eb673560349bcc6cf09705c8c2072f9956b197172c6688'
    with ZipFile(archive) as z:
        [native] = [name for name in z.namelist() if name.startswith('ps2run_')]
        lines = z.read(native).splitlines()
    records = []
    for line in lines:
        if not line.startswith((b'[qmap-right] f=43311 ', b'[qmap-right] f=43312 ')):
            continue
        row = dict(field.split('=', 1) for field in line.decode().split()[1:])
        if int(row['slot'], 16) not in SLOTS or row['phase'] == 'list':
            continue
        assert row['phase'] == 'cull' and row['mask'] == 'd'
        records.append(row)
    assert [int(r['slot'], 16) for r in records] == list(SLOTS) * 2
    assert [r['bank'] for r in records] == ['70002000'] * 3 + ['70000000'] * 3
    payload = tmp_path / 'observed.bin'
    with payload.open('wb') as stream:
        for r in records:
            stream.write(struct.pack('<10I', *(int(r[k], 16) for k in ('sp', 'ctx', 'slot', 'data', 'bank', 'end')),
                                     int(r['qwc']), *(int(r[k], 16) for k in ('xlim', 'ylim', 'mask'))))
            for key, length in (('slot48', 48), ('desc48', 48), ('rec20', 20), ('flat', 80), ('xyz4', 64), ('own_table', 320)):
                data = bytes.fromhex(r[key])
                assert len(data) == length
                stream.write(data)
    source = tmp_path / 'capture.cpp'
    source.write_text(CPU)
    exe = tmp_path / 'capture'
    subprocess.run([os.environ.get('CXX', 'clang++'), '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all',
                    '-I' + str(ROOT / 'upstream/runtime/runtime/include'), str(source), '-o', str(exe)],
                   check=True, timeout=90)
    subprocess.run([str(exe), str(payload)], check=True, timeout=30,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
