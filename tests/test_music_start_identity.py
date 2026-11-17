"""Execute the original archive-0 stream start bridge, without audio playback."""
from pathlib import Path
import hashlib, os, struct, subprocess, tempfile, unittest
ROOT = Path(__file__).resolve().parents[1]
ELF_SHA = "2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15"
SOURCE_SHA = "3970b861f5bd72f8f4524ef9bf010100feac1f6029c8ba590596824130a5011b"

def run_bridge(raw, elf):
    boot = Path(elf).read_bytes()
    if hashlib.sha256(boot).hexdigest() != ELF_SHA:
        raise ValueError("unsupported ELF")
    text = (Path(raw) / "unit_0012.cpp").read_text()
    body = text[text.index("L_00148298:"):text.index("L_00148348:")]
    if hashlib.sha256(body.encode()).hexdigest() != SOURCE_SHA:
        raise ValueError("original stream bridge drift")
    def region(va, size):
        ph = struct.unpack_from("<I", boot, 28)[0]
        width, count = struct.unpack_from("<HH", boot, 42)
        for i in range(count):
            typ, off, addr, _, length, *_ = struct.unpack_from("<8I", boot, ph+i*width)
            if typ == 1 and addr <= va and va+size <= addr+length:
                return boot[off+va-addr:off+va-addr+size]
        raise ValueError("missing original table")
    channels = region(0x5910d0, 121*2)
    hall = region(0x8963d0, 99*16)
    ids = [struct.unpack_from("<i", hall, i*16+4)[0] for i in range(99)]
    if len(set(ids)) != 99 or not all(0 <= i < 121 for i in ids):
        raise ValueError("Music Hall profile drift")
    code = r"""
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>
#include <stdexcept>
#include "ps2/cpu.hpp"
#include "ps2/mmi.hpp"
namespace ps2 {
std::vector<unsigned char> ram(32*1024*1024);
void set32(Reg128&r,std::uint32_t x){r.sd[0]=static_cast<std::int32_t>(x);}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
template<class T>T load(unsigned a){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);T v;std::memcpy(&v,&ram[a],sizeof v);return v;}
template<class T>void store(unsigned a,T v){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);std::memcpy(&ram[a],&v,sizeof v);}
auto ld16(unsigned a){return load<std::uint16_t>(a);}auto ld32(unsigned a){return load<std::uint32_t>(a);}auto ld64(unsigned a){return load<std::uint64_t>(a);}
void st16(unsigned a,std::uint16_t v){store(a,v);}void st32(unsigned a,std::uint32_t v){store(a,v);}void st64(unsigned a,std::uint64_t v){store(a,v);}
}
namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192,kUnwind=1;
unsigned starts,flushes,handle,archive,member;
// Deliberate call-boundary observers, not an emulated audio device or scheduler.
void unit_00AA(Cpu&c,unsigned e,unsigned){assert(e==325);++starts;handle=c.r[4].w[0];archive=c.r[5].w[0];member=c.r[6].w[0];c.pc=c.r[31].w[0];}
void unit_00A8(Cpu&c,unsigned e,unsigned){assert(e==34);++flushes;c.pc=c.r[31].w[0];}
void unit_0012(Cpu&c,unsigned e,unsigned depth){switch(e){case 29:goto L_00148298;case 31:goto L_001482D0;default:throw std::runtime_error("outside archive-0 bridge");}
""" + body + r"""
}
}
int main(int argc,char**argv){using namespace ps2;assert(argc==2);std::ifstream f(argv[1],std::ios::binary);f.read((char*)&ram[0x5910d0],242);assert(f.gcount()==242);
for(unsigned id=0;id<121;++id){
 auto channel=static_cast<int16_t>(ld16(0x5910d0+id*2));assert(channel>=0&&channel<4);
 for(unsigned k=0;k<4;++k)st32(0xc40720+4*k,0x10000+0x100*k);
 Cpu c{};set32(c.r[4],0);set32(c.r[5],id);set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);set32(c.r[16],0x1234);set32(c.r[17],0x5678);c.budget=10000;
 gen::starts=gen::flushes=0;gen::unit_0012(c,31,0);
 assert(gen::starts==1&&gen::flushes==1&&gen::archive==0&&gen::member==id&&gen::handle==0x10000+0x100*channel);
 assert(ld32(0xc40730+12*channel)==0&&ld32(0xc40734+12*channel)==id&&ld32(0xc40738+12*channel)==0);
 assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000&&c.r[16].w[0]==0x1234&&c.r[17].w[0]==0x5678);
}
std::cout<<"121 exact archive/member starts; no playback\n";
}
"""
    with tempfile.TemporaryDirectory() as folder:
        folder = Path(folder)
        source = folder / "original.cpp"
        source.write_text(code)
        data = folder / "private-channel-table.bin"
        data.write_bytes(channels)
        exe = folder / "bridge"
        subprocess.run([os.environ.get("CXX", "g++"), "-std=c++20", "-O1", "-fsanitize=address,undefined", "-fno-sanitize-recover=all", "-no-pie", "-I"+str(ROOT/"upstream/runtime/runtime/include"), str(source), "-o", str(exe)], check=True, timeout=60)
        subprocess.run([str(exe), str(data)], check=True, timeout=15)
    return len(ids)

class MusicStartIdentity(unittest.TestCase):
    def test_original_archive_member_bridge(self):
        if not os.environ.get("AT1_GENERATED") or not os.environ.get("AT1_ELF"):
            self.skipTest("private original source and ELF required")
        self.assertEqual(run_bridge(os.environ["AT1_GENERATED"], os.environ["AT1_ELF"]), 99)

if __name__ == "__main__":
    unittest.main()
