"""Real owning parser, linked without CPU/guest/runtime headers or original assets."""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import shlex
import shutil
import struct
import subprocess

import pytest
from test_native_resource_manifest import package_fixture

ROOT = Path(__file__).resolve().parents[2]


def test_isolated_package_implementation(tmp_path):
    include = tmp_path/'include';include.mkdir()
    for name in ('at1_resource_package.hpp', 'at1_resource_manifest.hpp',
                 'at1_resource_identity.hpp', 'at1_resource_provider.hpp', 'at1_sha256.hpp'):
        shutil.copyfile(ROOT/'native'/name, include/name)
    # No include path to native/ or runtime/. No guest stubs or linker GC may
    # mask dependencies. This is the production implementation, not a mock.
    shutil.copyfile(ROOT/'native/at1_resource_package.cpp', include/'at1_resource_package.cpp')
    blob, receipt, *_ = package_fixture(tmp_path/'source', 2)
    rows=[]
    def case(label, data, accepted, rebind=True):
        (tmp_path/(label+'.bin')).write_bytes(data)
        r=dict(receipt)
        if rebind:r.update(blob_bytes=len(data),blob_sha256=hashlib.sha256(data).hexdigest())
        values=[*(json.dumps(r[k]) for k in ('elf_sha256','blob_sha256','pack_sha256')),
                *(str(r[k])+'u' for k in ('blob_bytes','asset_count','root_ordinal','root_sector','root_size','inner_elf_offset')),
                json.dumps(r['root_name'])]
        rows.append('{'+json.dumps(label+'.bin')+',{'+','.join(values)+'},'+str(accepted).lower()+'}')
    case('valid',blob,True)
    bad=bytearray(blob);bad[-1]^=1
    case('bad-binding',bad,False,False)
    case('bad-payload-digest',bad,False)
    for label,offset,value in [('magic',0,0),('count',12,3),('payload-offset',24,0xffffffff),
        ('reserved',112,1),('ordinal',128+128,1),('source-size',128+136,0),
        ('decoded-size',128+140,0xffffffff),('extent',128+144,0xffffffff),
        ('row-flags',128+148,1),('row-reserved',128+216,1)]:
        bad=bytearray(blob);struct.pack_into('<I',bad,offset,value);case(label,bad,False)
    for label,source,logical in [('path','../x.tm2.lzr','../x.tm2'),('alias','x.tm2.lzr','y.tm2'),
                                ('format','x.bin.lzr','x.bin')]:
        bad=bytearray(blob);bad[128:192]=source.encode().ljust(64,b'\0');bad[192:256]=logical.encode().ljust(64,b'\0');case(label,bad,False)
    offset=receipt['assets'][0]['payload_offset']
    for label,at,value in [('tim2-magic',0,0),('tim2-version',4,5),('tim2-total',16,0xffffffff)]:
        bad=bytearray(blob)
        if at==4:bad[offset+at]=value
        else:struct.pack_into('<I',bad,offset+at,value)
        size=receipt['assets'][0]['decoded_size']
        bad[128+184:128+216]=hashlib.sha256(bad[offset:offset+size]).digest()
        case(label,bad,False)
    case('truncated',blob[:-1],False)
    case('trailing',blob+b'\0',False)
    (tmp_path/'cases.hpp').write_text('static const Case cases[]={'+','.join(rows)+'};\n')
    expected=json.dumps(receipt['assets'][0]['asset_id'])
    driver=r'''
#include "at1_resource_package.hpp"
#include <cassert>
#include <fstream>
#include <iterator>
using namespace ps2::at1_native_resources;
struct Case {const char *file;PackageBinding binding;bool accepted;};
#include "cases.hpp"
int main(int argc,char**argv) {
    assert(argc==2);
    Package p;
    for(const auto &c:cases) {
        std::ifstream f(std::string(argv[1])+"/"+c.file,std::ios::binary);
        assert(f);
        std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(f)),{});
        std::string error;
        for(bool owned:{false,true}) {
            auto data=bytes;const auto *address=data.data();
            assert((owned?p.load_owned(std::move(data),error,c.binding):p.load(data,error,c.binding))==c.accepted);
            assert(p.ready()==c.accepted);
            if(!c.accepted) {
                assert(!error.empty() && p.assets().empty() && p.digest().empty());
                assert(!p.source_catalog() && p.payload(0).empty() && !p.find("res/TIM/test/asset-000.tm2"));
                continue;
            }
            assert(error.empty() && p.assets().size()==2);
            assert(p.digest()==c.binding.blob_sha256);
            const auto *a=p.find("res/TIM/test/asset-000.tm2");assert(a && a->ordinal==0);
            assert(a->asset_id==EXPECTED_ID);
            assert(!p.find("unknown") && p.payload(999).empty());
            auto payload=p.payload(0);assert(payload.size()==a->decoded_size);
            if(owned)assert(payload.data()==address+a->offset);
            else assert(payload.data()!=address+a->offset);
            auto catalog=p.source_catalog();assert(catalog && catalog==p.source_catalog());
            assert(catalog->assets.size()==2 && catalog->assets[0].tim2==std::vector<std::uint8_t>(payload.begin(),payload.end()));
            const auto snapshot=catalog->assets[0].tim2;
            assert(!p.load({},error,c.binding));
            assert(!p.ready() && !p.source_catalog());
            assert(catalog->assets[0].tim2==snapshot); // published owner survives reload
        }
    }
}
'''.replace('EXPECTED_ID',expected)
    (tmp_path/'driver.cpp').write_text(driver)
    compiler=shlex.split(os.environ.get('CXX','g++'))
    if not compiler or not shutil.which(compiler[0]):pytest.skip('C++20 compiler unavailable')
    flags=['-std=c++20','-O1','-g','-Wall','-Wextra','-Werror']
    if os.environ.get('AT1_RESOURCE_SANITIZE')=='1':flags+=['-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie']
    exe=tmp_path/'package'
    build=subprocess.run([*compiler,*flags,'-I'+str(include),str(tmp_path/'driver.cpp'),str(include/'at1_resource_package.cpp'),'-o',str(exe)],capture_output=True,text=True,timeout=180)
    assert build.returncode==0,build.stdout+build.stderr
    run=subprocess.run([str(exe),str(tmp_path)],capture_output=True,text=True,timeout=60)
    assert run.returncode==0,run.stdout+run.stderr


def test_implementation_single_owner_boundary():
    owner=(ROOT/'native/at1_native_resources.cpp').read_text()
    parser=(ROOT/'native/at1_resource_package.cpp').read_text()
    assert 'Package::load' not in owner
    assert 'Session::' not in parser and 'ps2/' not in parser
    assert not (ROOT/'upstream/runtime/runtime/src/at1_resource_package.cpp').exists()


def test_production_translation_unit_delivery():
    import package_port
    import resource_profile
    builder=package_port.build_helper()
    public='native/at1_resource_package.cpp'
    staged='runtime/src/at1_resource_package.cpp'
    assert builder._NATIVE_SOURCES.package_native_sources()[public] == public
    assert not (ROOT/'upstream/runtime'/staged).exists()
    assert public in resource_profile.build_inputs(ROOT)
    assert 'at1_resource_package.cpp' in package_port.COMPONENT_NATIVE_FILES
    assert '${AT1_NATIVE_SOURCE_DIR}/at1_resource_package.cpp' in (ROOT/'upstream/runtime/CMakeLists.txt').read_text()
