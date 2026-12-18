"""Execute the original archive-0 stream start bridge, without audio playback."""
import os
from pathlib import Path
import struct
import unittest

from retail_audio_probe import original_span, probe, retail_image


def run_bridge(raw, elf):
    image = retail_image(Path(elf).read_bytes())
    body = original_span(raw, '0012', 0x148298, 0x148348,
                         '58f8e3fe64a17406e365dd910c4091dc4a447a5b67474a435bed1bca00e59818')
    channels = image.read(0x5910d0, 121 * 2)
    hall = image.read(0x8963d0, 99 * 16)
    ids = [struct.unpack_from("<i", hall, i*16+4)[0] for i in range(99)]
    if len(set(ids)) != 99 or not all(0 <= i < 121 for i in ids):
        raise ValueError("Music Hall profile drift")
    code = r"""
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
    assert probe(code, channels).strip() == '121 exact archive/member starts; no playback'
    return len(ids)


class MusicStartIdentity(unittest.TestCase):
    def test_original_archive_member_bridge(self):
        if not os.environ.get("AT1_GENERATED") or not os.environ.get("AT1_ELF"):
            self.skipTest("private original source and ELF required")
        self.assertEqual(run_bridge(os.environ["AT1_GENERATED"], os.environ["AT1_ELF"]), 99)

if __name__ == "__main__":
    unittest.main()
