"""CPU-free owning package declaration, exact class layout and source delivery."""
import ast
import hashlib
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]
PIN='0e4384241ea080c804f03a806e1a9f78898553ec97af05381abb6c5142366b8c'

def declaration():
    data=(ROOT/'native/at1_resource_package.hpp').read_text()
    return data[data.index('class Package {'):data.rfind('}\n')]

class PackageBoundaryTests(unittest.TestCase):
    def test_exact_class_and_mirrors(self):
        block=declaration()
        self.assertEqual(hashlib.sha256(block.encode()).hexdigest(),PIN)
        old=(ROOT/'native/at1_native_resources.hpp').read_text()
        self.assertNotIn('class Package {',old)
        self.assertIn('#include "at1_resource_package.hpp"',old)
        for name in ('at1_native_resources.hpp','at1_resource_package.hpp'):
            self.assertEqual((ROOT/'native'/name).read_bytes(),(ROOT/'upstream/runtime/runtime/include'/name).read_bytes())

    def test_standalone_without_guest_headers_and_layout_parity(self):
        compiler=shlex.split(os.environ.get('CXX','c++'))
        if not shutil.which(compiler[0]):self.skipTest('C++ compiler unavailable')
        with tempfile.TemporaryDirectory() as d:
            root=Path(d)
            for name in ('at1_resource_package.hpp','at1_resource_manifest.hpp','at1_resource_identity.hpp','at1_resource_provider.hpp'):
                (root/name).write_bytes((ROOT/'native'/name).read_bytes())
            original=declaration().replace('class Package {','class OriginalPackage {',1)
            source='''#include "at1_resource_package.hpp"
#include <type_traits>
#include <utility>
namespace ps2::at1_native_resources {
'''+original+'''
static_assert(sizeof(Package)==sizeof(OriginalPackage));
static_assert(alignof(Package)==alignof(OriginalPackage));
static_assert(std::is_copy_constructible_v<Package>==std::is_copy_constructible_v<OriginalPackage>);
static_assert(std::is_nothrow_move_constructible_v<Package>==std::is_nothrow_move_constructible_v<OriginalPackage>);
static_assert(std::is_same_v<decltype(&Package::load), bool(Package::*)(std::span<const std::uint8_t>,std::string&,const PackageBinding&)>);
}
int main(){ps2::at1_native_resources::Package a; auto b=std::move(a); return b.ready()?1:0;}
'''.replace('>==','> ==')
            (root/'probe.cpp').write_text(source)
            run=subprocess.run([*compiler,'-std=c++20','-Wall','-Wextra','-Werror','-I'+str(root),str(root/'probe.cpp'),'-o',str(root/'probe')],capture_output=True,text=True)
            self.assertEqual(run.returncode,0,run.stderr)
            self.assertEqual(subprocess.run([str(root/'probe')]).returncode,0)

    def test_delivery_inventories(self):
        trees={n:ast.parse((ROOT/'tools'/n).read_text()) for n in ('resource_profile.py','build_windows.py','package_port.py')}
        def assignment(tree,name):
            node=next(n for n in tree.body if isinstance(n,ast.Assign) and any(isinstance(t,ast.Name) and t.id==name for t in n.targets))
            return ast.literal_eval(node.value)
        self.assertIn('native/at1_resource_package.hpp',assignment(trees['resource_profile.py'],'BUILD_INPUTS'))
        self.assertIn('at1_resource_package.hpp',assignment(trees['package_port.py'],'SLICE_NATIVE_FILES'))
        found=False
        for n in trees['build_windows.py'].body:
            if isinstance(n,ast.Assign) and len(n.targets)==1 and isinstance(n.targets[0],ast.Subscript):
                target=n.targets[0]
                if isinstance(target.value,ast.Name) and target.value.id=='SLICE_NATIVE_SOURCES' and ast.literal_eval(target.slice)=='native/at1_resource_package.hpp':
                    self.assertEqual(ast.literal_eval(n.value),'runtime/include/at1_resource_package.hpp');found=True
        self.assertTrue(found)
