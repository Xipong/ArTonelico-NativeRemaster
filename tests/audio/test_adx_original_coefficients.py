"""Pinned original common-disc coefficient path; no original code/data embedded."""
import os
from pathlib import Path
import unittest

from retail_audio_probe import original_span, probe, retail_image


def original_coefficients(generated, elf):
    table = retail_image(Path(elf).read_bytes()).read(0xa75c2c, 32)
    builder = original_span(generated, '00A6', 0x39a578, 0x39a6d8, '4d82ed2c3a5bb167bef99ab0510203eed858241502bf609aa45eb0d107df7745')
    cosine = original_span(generated, '00B2', 0x3cae98, 0x3caf48, 'd37ca4d361ce7f3587999c06a25ef982556eba5a797804ea1e4210a9507b1f22')
    polynomial = original_span(generated, '00B3', 0x3cf198, 0x3cf2e8, 'b6c0e169a680ff28814c281748e2e11e0ff29f141511e551de73e98a469c292e')
    code = r'''
void unit_00B2(Cpu&,unsigned,unsigned);void unit_00B3(Cpu&,unsigned,unsigned);
'''
    code += 'void unit_00B3(Cpu&c,unsigned e,unsigned depth){if(e!=327)throw std::runtime_error("outside common cosine path");'+polynomial+'}\n'
    code += 'void unit_00B2(Cpu&c,unsigned e,unsigned depth){if(e!=278)throw std::runtime_error("outside common builder path");'+cosine+'}\n'
    code += 'void coeff(Cpu&c,unsigned depth){'+builder+'}\n}\n'
    code += r'''
int main(int argc,char**argv){using namespace ps2;assert(argc==2);std::ifstream f(argv[1],std::ios::binary);f.read((char*)&ram[0xa75c2c],32);assert(f.gcount()==32);
 Cpu c{};set32(c.r[4],500);set32(c.r[5],48000);set32(c.r[6],256);set32(c.r[7],258);set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);c.budget=100000;
 gen::coeff(c,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);std::cout<<int16_t(ld16(256))<<" "<<int16_t(ld16(258))<<"\n";}
'''
    return tuple(map(int, probe(code, table).split()))


class OriginalCoefficients(unittest.TestCase):
    def test_common_disc_cutoff(self):
        if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):
            self.skipTest('private generated/ELF required')
        self.assertEqual(original_coefficients(os.environ['AT1_GENERATED'], os.environ['AT1_ELF']), (7400, -3342))


if __name__ == '__main__':
    unittest.main()
