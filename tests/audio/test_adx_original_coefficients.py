"""Pinned original common-disc coefficient path; no original code/data embedded."""
from pathlib import Path
import hashlib,os,struct,subprocess,tempfile,unittest
ROOT=Path(__file__).resolve().parents[2]
ELF_SHA='2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
def original_coefficients(generated,elf):
 boot=Path(elf).read_bytes()
 if hashlib.sha256(boot).hexdigest()!=ELF_SHA:raise ValueError('unsupported ELF')
 def part(unit,start,end,pin):
  text=(Path(generated)/f'unit_{unit}.cpp').read_text();text=text[text.index(f'L_{start:08X}:'):text.index(f'L_{end:08X}:')]
  if hashlib.sha256(text.encode()).hexdigest()!=pin:raise ValueError('original source drift')
  return text
 builder=part('00A6',0x39a578,0x39a6d8,'99d30b87901e3be962a3fbb7671fd073526e5e98dd3185b413de9fca61b67ca9')
 cosine=part('00B2',0x3cae98,0x3caf48,'b5e428e89eaa454fdda5096c7c325bbf40d5204732fefb78e51f2cfb192a62b3')
 polynomial=part('00B3',0x3cf198,0x3cf2e8,'b6c0e169a680ff28814c281748e2e11e0ff29f141511e551de73e98a469c292e')
 table=None;ph=struct.unpack_from('<I',boot,28)[0];width,count=struct.unpack_from('<HH',boot,42)
 for i in range(count):
  typ,off,va,_,size,*_=struct.unpack_from('<8I',boot,ph+i*width)
  if typ==1 and va<=0xa75c2c and 0xa75c2c+32<=va+size:table=boot[off+0xa75c2c-va:off+0xa75c2c-va+32]
 if table is None or len(table)!=32:raise ValueError('coefficient constants unavailable')
 code=r'''
#include <cassert>
#include <cstring>
#include <fstream>
#include <iostream>
#include <vector>
#include <stdexcept>
#include "ps2/cpu.hpp"
#include "ps2/mmi.hpp"
#include "ps2/fpu.hpp"
namespace ps2 {
std::vector<unsigned char> ram(32*1024*1024);
void set32(Reg128&r,std::uint32_t x){r.sd[0]=static_cast<std::int32_t>(x);}
void fpu_compare(Cpu&c,bool t){c.fcr31=t?(c.fcr31|kFpuCondition):(c.fcr31&~kFpuCondition);}
bool preempt(Cpu&){throw std::runtime_error("unexpected preemption");}
template<class T>T load(unsigned a){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);T v;std::memcpy(&v,&ram[a],sizeof v);return v;}
template<class T>void store(unsigned a,T v){assert(a<=ram.size()&&sizeof(T)<=ram.size()-a);std::memcpy(&ram[a],&v,sizeof v);}
auto ld8(unsigned a){return load<std::uint8_t>(a);}auto ld16(unsigned a){return load<std::uint16_t>(a);}auto ld32(unsigned a){return load<std::uint32_t>(a);}auto ld64(unsigned a){return load<std::uint64_t>(a);}
void st8(unsigned a,std::uint8_t v){store(a,v);}void st16(unsigned a,std::uint16_t v){store(a,v);}void st32(unsigned a,std::uint32_t v){store(a,v);}void st64(unsigned a,std::uint64_t v){store(a,v);}
}
namespace gen {using namespace ps2;constexpr unsigned kMaxDepth=192,kUnwind=1;
void unit_00B2(Cpu&,unsigned,unsigned);void unit_00B3(Cpu&,unsigned,unsigned);
'''
 code+='void unit_00B3(Cpu&c,unsigned e,unsigned depth){if(e!=327)throw std::runtime_error("outside common cosine path");'+polynomial+'}\n'
 code+='void unit_00B2(Cpu&c,unsigned e,unsigned depth){if(e!=278)throw std::runtime_error("outside common builder path");'+cosine+'}\n'
 code+='void coeff(Cpu&c,unsigned depth){'+builder+'}\n}\n'
 code+=r'''
int main(int argc,char**argv){using namespace ps2;assert(argc==2);std::ifstream f(argv[1],std::ios::binary);f.read((char*)&ram[0xa75c2c],32);assert(f.gcount()==32);
 Cpu c{};set32(c.r[4],500);set32(c.r[5],48000);set32(c.r[6],256);set32(c.r[7],258);set32(c.r[29],0x1f00000);set32(c.r[31],0xdeadbeef);c.budget=100000;
 gen::coeff(c,0);assert(c.pc==0xdeadbeef&&c.r[29].w[0]==0x1f00000);std::cout<<int16_t(ld16(256))<<" "<<int16_t(ld16(258))<<"\n";}
'''
 with tempfile.TemporaryDirectory() as folder:
  folder=Path(folder);src=folder/'test.cpp';src.write_text(code);data=folder/'private-table.bin';data.write_bytes(table);exe=folder/'test'
  subprocess.run([os.environ.get('CXX','g++'),'-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'upstream/runtime/runtime/include'),str(src),'-o',str(exe)],check=True,timeout=60)
  result=subprocess.run([str(exe),str(data)],capture_output=True,text=True,timeout=15)
  assert result.returncode == 0, result.stdout + result.stderr
  return tuple(map(int,result.stdout.split()))
class OriginalCoefficients(unittest.TestCase):
 def test_common_disc_cutoff(self):
  if not os.environ.get('AT1_GENERATED') or not os.environ.get('AT1_ELF'):self.skipTest('private generated/ELF required')
  self.assertEqual(original_coefficients(os.environ['AT1_GENERATED'],os.environ['AT1_ELF']),(7400,-3342))
if __name__=='__main__':unittest.main()
