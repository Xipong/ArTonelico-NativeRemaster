"""CPU-independent file transport; synthetic bytes, no original assets."""
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess

import pytest
from test_native_resource_manifest import package_fixture
import resource_directory
import resource_profile
import package_port

ROOT=Path(__file__).resolve().parents[1]


def test_isolated_transport_and_independent_admission(tmp_path):
    blob,receipt,*_=package_fixture(tmp_path/'source',2)
    good=tmp_path/'good.at1res';good.write_bytes(blob)
    directory=tmp_path/'good-directory'
    resource_directory.export(good,directory,receipt['blob_sha256'])
    rows=[('good.at1res',True,True),('good-directory',True,True),('missing',False,False)]
    (tmp_path/'short').write_bytes(blob[:-1]);rows.append(('short',False,False))
    (tmp_path/'long').write_bytes(blob+b'x');rows.append(('long',False,False))
    corrupt=bytearray(blob);corrupt[-1]^=1
    (tmp_path/'corrupt-blob').write_bytes(corrupt);rows.append(('corrupt-blob',True,False))
    for label in ('missing-index','short-index','count','geometry','offset','oversize',
                  'missing-member','short-member','long-member','corrupt-member','extra-file'):
        target=tmp_path/label;shutil.copytree(directory,target)
        index=target/'index.at1res';member=target/'00000001.bin'
        if label=='missing-index':index.unlink()
        elif label=='short-index':index.write_bytes(index.read_bytes()[:-1])
        elif label in ('count','geometry','offset','oversize'):
            data=bytearray(index.read_bytes());at={'count':12,'geometry':24,'offset':128+144,'oversize':128+140}[label]
            struct.pack_into('<I',data,at,0xffffffff);index.write_bytes(data)
        elif label=='missing-member':member.unlink()
        elif label=='short-member':member.write_bytes(member.read_bytes()[:-1])
        elif label=='long-member':member.write_bytes(member.read_bytes()+b'x')
        elif label=='corrupt-member':
            data=bytearray(member.read_bytes());data[-1]^=1;member.write_bytes(data)
        elif label=='extra-file':(target/'unused').write_bytes(b'not loaded')
        rows.append((label,label in ('corrupt-member','extra-file'),label=='extra-file'))
    for label,member in [('root-link',None),('index-link','index.at1res'),('payload-link','00000000.bin')]:
        target=tmp_path/label
        if member:
            shutil.copytree(directory,target);(target/member).unlink();(target/member).symlink_to(directory/member)
        else:target.symlink_to(directory,target_is_directory=True)
        rows.append((label,False,False))
    include=tmp_path/'include';include.mkdir()
    for name in ('at1_resource_file.hpp','at1_resource_file.cpp','at1_resource_package.hpp','at1_resource_package.cpp',
                 'at1_resource_manifest.hpp','at1_resource_identity.hpp','at1_resource_provider.hpp'):
        shutil.copyfile(ROOT/'native'/name,include/name)
    strings=','.join(json.dumps(receipt[k]) for k in ('elf_sha256','blob_sha256','pack_sha256'))
    ints=','.join(str(receipt[k])+'u' for k in ('blob_bytes','asset_count','root_ordinal','root_sector','root_size','inner_elf_offset'))
    binding='{'+strings+','+ints+','+json.dumps(receipt['root_name'])+'}'
    cases=','.join('{'+json.dumps(n)+','+str(read).lower()+','+str(load).lower()+'}' for n,read,load in rows)
    source=r'''
#include "at1_resource_file.hpp"
#include "at1_resource_package.hpp"
#include <cassert>
#include <fstream>
#include <string>
#include <stdexcept>
using namespace ps2::at1_native_resources;
int main(int argc,char**argv) {
 assert(argc==2);const std::filesystem::path root=argv[1];
 const PackageBinding binding=BINDING;
 struct Case {const char*name;bool readable,admitted;};
 for(const auto &c: {CASES}) {
   std::vector<std::uint8_t> bytes;bool read=false;
   try{bytes=read_package_file(root/c.name,binding);read=true;}catch(const std::exception&){}
   assert(read==c.readable);
   if(read) {Package p;std::string error;assert(p.load_owned(std::move(bytes),error,binding)==c.admitted);}
 }
 for(auto size:{0u,127u,kMaximumResourceBytes+1}) {
   auto invalid=binding;invalid.blob_bytes=size;bool refused=false;
   try{read_package_file(root/"missing",invalid);}catch(const std::runtime_error&e){refused=std::string(e.what())=="AT1RES manifest size limit";}
   assert(refused);
 }
 auto snapshot=read_package_file(root/"good.at1res",binding);
 {std::ofstream out(root/"good.at1res",std::ios::binary|std::ios::trunc);out<<"changed";}
 Package p;std::string error;assert(p.load_owned(std::move(snapshot),error,binding));
}
'''.replace('BINDING',binding).replace('CASES',cases)
    # Explicit array avoids initializer-list deduction from aggregate literals.
    source=source.replace('for(const auto &c: {'+cases+'})', 'const Case cases[]={'+cases+'};\n for(const auto &c: cases)')
    (tmp_path/'driver.cpp').write_text(source)
    compiler=shlex.split(os.environ.get('CXX','g++'))
    if not compiler or not shutil.which(compiler[0]):pytest.skip('C++20 compiler unavailable')
    flags=['-std=c++20','-O1','-g','-Wall','-Wextra','-Werror']
    if os.environ.get('AT1_RESOURCE_SANITIZE')=='1':flags+=['-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie']
    exe=tmp_path/'file-check'
    run=subprocess.run([*compiler,*flags,'-I'+str(include),str(tmp_path/'driver.cpp'),str(include/'at1_resource_file.cpp'),str(include/'at1_resource_package.cpp'),'-o',str(exe)],capture_output=True,text=True,timeout=180)
    assert run.returncode==0,run.stdout+run.stderr
    run=subprocess.run([str(exe),str(tmp_path)],capture_output=True,text=True,timeout=60)
    assert run.returncode==0,run.stdout+run.stderr


def test_delivery_and_guest_boundary():
    builder=package_port.build_helper()
    for ext,folder in (('.hpp','include'),('.cpp','src')):
        name='at1_resource_file'+ext;public='native/'+name;staged='runtime/'+folder+'/'+name
        assert public in resource_profile.build_inputs(ROOT)
        assert name in package_port.SLICE_NATIVE_FILES
        if ext == '.cpp':
            assert builder.SLICE_NATIVE_SOURCES[public] == public
            assert not (ROOT/'upstream/runtime'/staged).exists()
        else:
            assert builder.SLICE_NATIVE_SOURCES[public] == staged
            assert (ROOT/public).read_bytes() == (ROOT/'upstream/runtime'/staged).read_bytes()
    assert '${AT1_NATIVE_SOURCE_DIR}/at1_resource_file.cpp' in (ROOT/'upstream/runtime/CMakeLists.txt').read_text()
    owner=(ROOT/'native/at1_native_resources.cpp').read_text()
    assert 'std::ifstream' not in owner and 'directory_package(' not in owner
    assert 'read_package_file(path,binding)' in owner
    assert 'ps2/' not in (ROOT/'native/at1_resource_file.cpp').read_text()


def test_resource_producer_requires_split_transport_and_parser(tmp_path):
    (tmp_path/'native').mkdir()
    owner=tmp_path/'native/at1_native_resources.cpp'
    required={'native/at1_resource_file.hpp','native/at1_resource_file.cpp',
              'native/at1_resource_package.cpp'}
    for body in ('bool Session::configure() {}',
                 'bool Package::load() {} // old self-contained IO',
                 'read_package_file(path,binding)'):
        owner.write_text(body)
        assert required.issubset(resource_profile.build_inputs(tmp_path))
    (tmp_path/'native/at1_resource_package.cpp').write_text('// split implementation')
    assert required.issubset(resource_profile.build_inputs(tmp_path))
