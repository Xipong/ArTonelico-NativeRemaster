from pathlib import Path
import os,subprocess,importlib.util,sys,ast
ROOT=Path(__file__).resolve().parents[1]
LEGACY = r'''inline bool legacy_inputs(std::uint32_t owner,Inputs&out)noexcept{
 if(!owner||(owner&15)||!range(owner,1916))return false;
 const auto flags=read<std::uint64_t>(owner+184);
 if(!(flags&(1ull<<48))||std::uint32_t(flags)||read<std::uint32_t>(owner+176)||read<std::uint32_t>(owner+180))return false;
 Inputs value;value.flags=flags;value.alpha=read<std::uint8_t>(owner+135);if(!value.alpha)return false;
 value.style=read<std::uint8_t>(owner+230);value.transform_address=read<std::uint32_t>(owner+256);
 value.resource_address=read<std::uint32_t>(owner+24);if(!value.resource_address||!range(value.resource_address,8))return false;value.cel=read<std::uint16_t>(owner+142);value.timer=read<std::uint16_t>(owner+144);
 for(unsigned i=0;i<3;++i)value.position[i]=read<std::uint32_t>(owner+1904+i*4);
 if(value.transform_address){if((value.transform_address&15)||!range(value.transform_address,48))return false;for(unsigned i=0;i<4;++i)value.offset[i]=read<std::uint32_t>(value.transform_address+32+i*4);}
 out=value;return true;
}'''
def test_layout(tmp_path):
    cpp=tmp_path/'test.cpp';cpp.write_text(r'''
#include "at1_hse_owner_layout.hpp"
#include <vector>
#include <cassert>
#include <random>
using Inputs=at1::hse_owner_layout::Inputs;
const std::uint8_t* ram=nullptr;std::size_t ram_bytes=0;
bool range(std::uint32_t at,std::size_t n){return ram&&at<=ram_bytes&&n<=ram_bytes-at;}
template<class T>T read(std::uint32_t at){T v{};if(range(at,sizeof v))std::memcpy(&v,ram+at,sizeof v);return v;}
'''+LEGACY+r'''
int main(){std::vector<std::uint8_t> bytes(16384);ram=bytes.data();ram_bytes=bytes.size();
 auto put=[&]<class T>(unsigned at,T value){std::memcpy(bytes.data()+at,&value,sizeof value);};
 auto compare=[&](unsigned owner){Inputs old{},now{};old.flags=now.flags=0x12345678;old.cel=now.cel=321;const auto before=old;const auto a=legacy_inputs(owner,old),b=at1::hse_owner_layout::read_inputs({ram,ram_bytes},owner,now);assert(a==b&&old==now);if(!a)assert(now==before);return b;};
 auto valid=[&]{std::fill(bytes.begin(),bytes.end(),0);put(256+184,1ull<<48);put(256+135,std::uint8_t(128));put(256+230,std::uint8_t(7));put(256+24,std::uint32_t(8192));put(256+142,std::uint16_t(12));put(256+144,std::uint16_t(6));for(unsigned i=0;i<3;++i)put(256+1904+i*4,0x7f800000u+i);};
 valid();assert(compare(256));put(256+256,std::uint32_t(4096));for(unsigned i=0;i<4;++i)put(4096+32+i*4,0xff800000u+i);assert(compare(256));
 for(unsigned address:{0u,1u,255u,257u,16384u,0xfffffff0u})assert(!compare(address));
 for(unsigned offset:{135u,176u,180u,184u,188u,230u,256u,24u,142u,144u,1904u}){valid();put(256+offset,std::uint32_t(0xffffffff));compare(256);}
 for(unsigned ptr:{0u,1u,16376u,16377u,16384u,0xfffffff0u}){valid();put(256+24,ptr);compare(256);put(256+256,ptr);compare(256);}
 valid();for(std::size_t n:{0u,256u,2171u,2172u,8199u,8200u,16384u}){ram_bytes=n;compare(256);}ram_bytes=bytes.size();ram=nullptr;assert(!compare(256));ram=bytes.data();
 std::mt19937 rng(12345);for(unsigned i=0;i<10000;++i){valid();for(unsigned j=0;j<5;++j)bytes[rng()%bytes.size()]=rng();compare(256);}
 valid();put(256+28,std::uint16_t(65535));put(256+30,std::uint16_t(1));put(256+32,0xffffffffu);auto xyz=at1::hse_owner_layout::read_output({ram,ram_bytes},256);assert((xyz==std::array<std::uint32_t,3>{65535,1,0xffffffffu}));
}
''');exe=tmp_path/'test'
    subprocess.run(['g++','-std=c++20','-O1','-fsanitize=address,undefined','-fno-sanitize-recover=all','-no-pie','-I'+str(ROOT/'native'),str(cpp),'-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True,env={**os.environ,'ASAN_OPTIONS':'detect_leaks=0'})

def test_header_delivery():
    for tool in ('resource_profile.py','build_windows.py','package_port.py'):
        assert 'at1_hse_owner_layout.hpp' in (ROOT/'tools'/tool).read_text()
    def module(name):
        spec=importlib.util.spec_from_file_location('layout_'+name,ROOT/'tools'/(name+'.py'))
        value=importlib.util.module_from_spec(spec);sys.modules[spec.name]=value;spec.loader.exec_module(value);return value
    build=module('build_windows');package=module('package_port')
    assert build.SLICE_NATIVE_SOURCES['native/at1_hse_owner_layout.hpp']=='runtime/include/at1_hse_owner_layout.hpp'
    assert 'at1_hse_owner_layout.hpp' in package.SLICE_NATIVE_FILES
    tree=ast.parse((ROOT/'tools/resource_profile.py').read_text())
    adapter=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and n.name=='adapter_sources')
    assert any(isinstance(n,ast.Constant) and n.value=='native/at1_hse_owner_layout.hpp' for n in ast.walk(adapter))
    header=(ROOT/'native/at1_hse_owner_hooks.hpp').read_text()
    assert '#include "at1_hse_owner_layout.hpp"' in header
    assert 'read_inputs(memory(),owner,out)' in header
