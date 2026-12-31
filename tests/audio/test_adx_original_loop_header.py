"""Pinned original loop-extension parser; no game code/assets committed.
AT1_GENERATED supplies private AOT. Optional AT1_ADX_PRIVATE_HEADERS is local-only
JSON containing header_hex records; bytes are never printed or written to repo.
"""
import hashlib,json,os, pathlib,subprocess,tempfile,unittest
class OriginalADXHeader(unittest.TestCase):
 def test_original_extension_thresholds(self):
  root=os.environ.get('AT1_GENERATED')
  if not root:self.skipTest('AT1_GENERATED unavailable')
  source=(pathlib.Path(root)/'unit_00A6.cpp').read_text()
  def part(a,b,pin):
   s=source[source.index(f'L_{a:08X}:'):source.index(f'L_{b:08X}:')]
   self.assertEqual(hashlib.sha256(s.encode()).hexdigest(),pin)
   return s
  version=part(0x39a980,0x39a9f8,'5d06723e0336102a6f10383dd6a23ce798522789a331a00ae1e5b7f70f739068')
  loop=part(0x39abf8,0x39ae58,'2443ad1ff7dcc8064377a44ed71d14e6d36b0e3b47cdf92886f152c79a1eb529')
  pre=r'''
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
union Reg { uint32_t w[4]; uint64_t d[2]; int64_t sd[2]; };
struct Cpu {Reg r[32]{}; int64_t budget=100000; uint32_t pc{};};
std::array<uint8_t,65536> ram{};
template<class T>T read(uint32_t a){assert(a<=ram.size()-sizeof(T));T v;std::memcpy(&v,ram.data()+a,sizeof v);return v;}
template<class T>void write(uint32_t a,T v){assert(a<=ram.size()-sizeof(T));std::memcpy(ram.data()+a,&v,sizeof v);}
uint8_t ld8(uint32_t a){return read<uint8_t>(a);} uint16_t ld16(uint32_t a){return read<uint16_t>(a);} uint32_t ld32(uint32_t a){return read<uint32_t>(a);} uint64_t ld64(uint32_t a){return read<uint64_t>(a);}
void st8(uint32_t a,uint8_t v){write(a,v);} void st16(uint32_t a,uint16_t v){write(a,v);} void st32(uint32_t a,uint32_t v){write(a,v);} void st64(uint32_t a,uint64_t v){write(a,v);}
void set32(Reg&r,uint32_t v){r.sd[0]=static_cast<int32_t>(v);} constexpr unsigned kMaxDepth=8;
#include "fixtures/scalar_gprs64.inc"
void unit_00A6(Cpu&,unsigned,unsigned);
'''
  body=pre+'void unit_00A6(Cpu&c,unsigned entry,unsigned depth){if(entry==192)goto L_0039A980;if(entry==197)goto L_0039ABF8;assert(false);return;\n'+version+loop+'}\n'+r'''
int main(){std::string hex;unsigned available;while(std::cin>>available>>hex){ram.fill(0xa5);assert(hex.size()/2<12000);for(size_t i=0;i<hex.size()/2;++i)ram[4096+i]=std::stoul(hex.substr(i*2,2),nullptr,16);Cpu c;c.r[4].d[0]=4096;c.r[5].d[0]=available;
 const unsigned out[]={256,264,272,280,288,296};for(unsigned i=0;i<6;++i)c.r[6+i].d[0]=out[i];c.r[29].d[0]=60000;c.r[31].d[0]=0xdeadbeef;st32(60000,304);unit_00A6(c,197,0);assert(c.pc==0xdeadbeef&&c.r[29].d[0]==60000);
 std::cout<<int32_t(c.r[2].w[0])<<' '<<ld16(264)<<' '<<ld32(256)<<' '<<ld16(272)<<' '<<ld32(280)<<' '<<ld32(288)<<' '<<ld32(296)<<' '<<ld32(304)<<'\n';}}
'''
  cases=[]; expected=[]
  def add(h,available,ext):
   cases.append(f'{available} {h.hex()}')
   off=34 if h[18]==4 else 22
   if not ext: expected.append([-1,0,0xa5a5a5a5,0xa5a5,0xa5a5a5a5,0xa5a5a5a5,0xa5a5a5a5,0xa5a5a5a5])
   else:expected.append([0,1,int.from_bytes(h[off-2:off],'big'),int.from_bytes(h[off+4:off+6],'big')]+[int.from_bytes(h[p:p+4],'big') for p in (off+6,off+10,off+14,off+18)])
  for v,threshold in [(3,48),(4,60)]:
   for n in [40,threshold-1,threshold,164]:
    h=bytearray(n);h[:2]=b'\x80\x00';h[2:4]=(n-4).to_bytes(2,'big');h[18]=v;off=34 if v==4 else 22
    if n>=threshold:
     h[off:off+2]=b'\x00\x01';h[off+4:off+6]=b'\x00\x02'
     for p,val in zip((off+6,off+10,off+14,off+18),(32,164,320,524)):h[p:p+4]=val.to_bytes(4,'big')
    elif v==4 and n==40:h[34:40]=b'(c)CRI'
    for available in [n,4096]:add(h,available,n>=threshold)
   h=bytearray(164);h[:2]=b'\x80\x00';h[2:4]=(160).to_bytes(2,'big');h[18]=v
   add(h,threshold-1,False)
  private=os.environ.get('AT1_ADX_PRIVATE_HEADERS')
  if private:
   records=json.loads(pathlib.Path(private).read_text())
   for record in records:
    h=bytes.fromhex(record['header_hex']);n=int.from_bytes(h[2:4],'big')+4
    for available in [len(h),4096]:add(h,available,n>=(60 if h[18]==4 else 48))
  with tempfile.TemporaryDirectory() as t:
   p=pathlib.Path(t);(p/'test.cpp').write_text(body)
   subprocess.run(['g++','-std=c++20','-O1','-g','-fsanitize=address,undefined','-fno-omit-frame-pointer','-I'+str(pathlib.Path(__file__).resolve().parents[1]),str(p/'test.cpp'),'-o',str(p/'test')],check=True)
   result=subprocess.run([str(p/'test')],input='\n'.join(cases)+'\n',text=True,capture_output=True)
   self.assertEqual(result.returncode,0,result.stdout+result.stderr)
   actual=[[int(x) for x in line.split()] for line in result.stdout.splitlines()]
   self.assertEqual(actual,expected)
if __name__=='__main__':unittest.main()
