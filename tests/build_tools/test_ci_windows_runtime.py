"""Offline validation of CI artifact exclusions and immutable dependencies."""
import importlib.util
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest import mock
import zipfile
ROOT=Path(__file__).resolve().parents[2]
spec=importlib.util.spec_from_file_location('ci_windows_runtime',ROOT/'tools/ci_windows_runtime.py')
ci=importlib.util.module_from_spec(spec);spec.loader.exec_module(ci)
class SDKCache(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name);self.downloads=[]
        files={
            'llvm':['llvm-mingw-20260616-ucrt-x86_64/bin/' + name
                    for name in ('clang++.exe', *ci.COMPILER_DLLS)],
            'cmake':['cmake-3.31.8-windows-x86_64/bin/cmake.exe'],
            'ninja':['ninja.exe'],
            'sdl':['SDL2-2.32.10/x86_64-w64-mingw32/bin/SDL2.dll',
                   'SDL2-2.32.10/x86_64-w64-mingw32/include/SDL2/SDL.h',
                   'SDL2-2.32.10/x86_64-w64-mingw32/lib/cmake/SDL2/sdl2-config.cmake'],
        }
        self.deps={}
        for name,members in files.items():
            archive=self.root/(name+'.zip')
            with zipfile.ZipFile(archive,'w') as zipped:
                for member in members:zipped.writestr(member,name.encode())
            self.deps[name]=(str(archive),hashlib.sha256(archive.read_bytes()).hexdigest())
        patch=mock.patch.object(ci,'DEPS',self.deps);patch.start();self.addCleanup(patch.stop)

    def download(self,url,destination):
        self.downloads.append(url);shutil.copyfile(url,destination)

    def test_repeat_build_does_not_download_or_reextract_sdk(self):
        root=self.root/'sdk'
        paths,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit);self.assertEqual(set(self.downloads),{url for url,_ in self.deps.values()})
        stamp=paths['cc'].stat().st_mtime_ns
        self.downloads.clear()
        _,hit=ci.prepare_dependencies(root,self.download)
        self.assertTrue(hit);self.assertEqual(self.downloads,[])
        self.assertEqual(paths['cc'].stat().st_mtime_ns,stamp)

    def test_missing_sdk_file_reinstalls_instead_of_using_partial_cache(self):
        root=self.root/'sdk'
        paths,_=ci.prepare_dependencies(root,self.download)
        runtime = paths['cc'].with_name('libunwind.dll')
        runtime.unlink();self.downloads.clear()
        _,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit)
        self.assertTrue(runtime.is_file())

    def test_download_failure_leaves_no_ready_cache_and_can_retry(self):
        root=self.root/'sdk'
        def interrupted(url,destination):
            if len(self.downloads)==2:raise OSError('interrupted')
            self.download(url,destination)
        with self.assertRaises(OSError):ci.prepare_dependencies(root,interrupted)
        self.assertFalse((root/'ready.json').exists())
        _,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit);self.assertTrue(ci.sdk_complete(root))

    def test_changed_sdk_pins_cannot_hit_previous_install(self):
        root=self.root/'sdk'
        ci.prepare_dependencies(root,self.download)
        old_key=ci.dependency_key();self.downloads.clear()
        archive=self.root/'ninja-new.zip'
        with zipfile.ZipFile(archive,'w') as zipped:zipped.writestr('ninja.exe',b'new compiler tooling')
        self.deps['ninja']=(str(archive),hashlib.sha256(archive.read_bytes()).hexdigest())
        self.assertNotEqual(old_key,ci.dependency_key())
        paths,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit);self.assertEqual(paths['ninja'].read_bytes(),b'new compiler tooling')

    def test_notice_cache_avoids_fetching_crates_and_omits_private_marker(self):
        calls=[]
        def prepare(path):
            calls.append(path);path.mkdir(parents=True)
            for name in ['LICENSE.MIT.txt','LICENSE.APACHE.txt','NOTICE.txt','source-inventory.txt']:
                (path/name).write_text('verified notice')
            return 23
        first=ci.prepare_notices(self.root/'notices',self.root/'out1',prepare)
        second=ci.prepare_notices(self.root/'notices',self.root/'out2',prepare)
        self.assertEqual(first,(23,False));self.assertEqual(second,(23,True))
        self.assertEqual(len(calls),1)
        self.assertFalse((self.root/'out2/ready.json').exists())

    def test_notice_cache_tracks_header_licenses(self):
        for name in ('LICENSE.MIT', 'LICENSE.BSD-3-Clause'):
            with self.subTest(name=name), mock.patch.object(ci, 'digest', return_value='same') as digest:
                key=ci.notice_key()
                digest.side_effect=lambda path: 'changed' if path.name==name else 'same'
                self.assertNotEqual(ci.notice_key(),key)

    def test_notice_cache_never_delivers_modified_or_legacy_receipts(self):
        cache_root=self.root/'notices'
        calls=[]
        def prepare(path):
            calls.append(path);path.mkdir(parents=True)
            for name in ('LICENSE.MIT.txt','LICENSE.APACHE.txt','NOTICE.txt','source-inventory.txt'):
                (path/name).write_bytes(b'verified notice')
            return 23
        cache=cache_root/ci.notice_key()
        ci.prepare_notices(cache_root,self.root/'out0',prepare)
        for index,change in enumerate((
            lambda: (cache/'NOTICE.txt').write_bytes(b''),
            lambda: (cache/'NOTICE.txt').write_bytes(b'other contents'),
            lambda: (cache/'NOTICE.txt').unlink(),
            lambda: (cache/'ready.json').write_text(json.dumps({'key':ci.notice_key(),'packages':23})),
            lambda: (cache/'unexpected').write_bytes(b'not a reviewed notice'),
        ),1):
            change()
            output=self.root/f'out{index}'
            self.assertEqual(ci.prepare_notices(cache_root,output,prepare),(23,False))
            self.assertEqual((output/'NOTICE.txt').read_bytes(),b'verified notice')
            self.assertFalse((output/'unexpected').exists())
        self.assertEqual(len(calls),6)


class CIWorkspaceIntegration(unittest.TestCase):
    """Exercise the actual driver staging and invocation path without Windows."""
    def test_repeat_build_reuses_unchanged_inputs_and_delivers_changed_generated_code(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory);src=root/'checkout';src.mkdir()
            def write(path,content):
                path.parent.mkdir(parents=True,exist_ok=True);path.write_text(content)
            # The real transform cache inventories its producer roots even
            # when the actual translation is supplied by the fixture.
            with mock.patch.object(sys, 'path', [str(ROOT/'tools'), *sys.path]):
                from aot_stage import AOT_TOOL_ROOTS
            for tool in (*AOT_TOOL_ROOTS, 'tools/build_workspace.py'):
                write(src/tool, '# fixture producer\n')
            write(src/'upstream/runtime/host/main.cpp','int main() {}\n')
            write(src/'upstream/runtime/LICENSE','runtime license')
            write(src/'upstream/runtime/runtime/src/ipu/NOTICE','ipu notice')
            write(src/'native/port_launcher.cpp','int launcher;\n')
            header = 'native/stb_truetype.h'
            (src/header).write_bytes((ROOT/header).read_bytes())
            write(src/'upstream/runtime/core/engine/vulkan/Cargo.lock','Vulkan lock fixture')
            write(root/'vulkan.a','Vulkan archive fixture')
            write(src/'licenses/project.txt','project license')
            subprocess.run(['git','init','-q',src],check=True)
            subprocess.run(['git','-C',src,'add','.'],check=True)
            subprocess.run(['git','-C',src,'-c','user.name=Fixture','-c','user.email=fixture@example.invalid',
                            'commit','-qm','fixture'],check=True)
            sdk=ci.sdk_paths(root/'sdk')
            for name in ('cc','cmake','ninja'):write(sdk[name],'tool')
            for name in ci.COMPILER_DLLS:write(sdk['cc'].with_name(name),'dll')
            write(sdk['sdl']/'bin/SDL2.dll','dll')
            write(sdk['sdl']/'include/SDL2/SDL.h','SDL license')
            write(root/'boot.elf','ELF fixture')
            commands=[];game_text=['int game;\n'];configured={}
            def invoke(*args,**kwargs):
                args=[str(value) for value in args];commands.append(args)
                if args[0]==str(sdk['cmake']):
                    if '-B' in args:
                        build=Path(args[args.index('-B')+1])
                        generated=next((arg.split('=',1)[1] for arg in args
                                        if arg.startswith('-DPS2_GENERATED=')), '')
                        configured[build]=Path(generated) if generated else None
                        write(build/'build.ninja','retained graph')
                    else:
                        build=Path(args[args.index('--build')+1]);target=args[args.index('--target')+1]
                        # The compiler double consumes the source selected by
                        # its configure action. Stale staging now changes the
                        # delivered bytes, rather than merely a call counter.
                        generated=configured[build]
                        content=(generated/'unit_0000.cpp').read_text() if generated else 'translator:'+game_text[0]
                        write(build/(target+'.exe'),content)
                elif args[0].endswith('eerecomp.exe'):
                    generated = Path(args[args.index('--out')+1])
                    write(generated/'unit_0000.cpp', game_text[0])
                    write(generated/'units.hpp', '#pragma once\n')
                return SimpleNamespace(stdout='--game-data --render-percent',returncode=0)
            def compile_boundary(raw, elf, runtime, **options):
                # This fixture exercises compiler staging; the actual admitted
                # compilation is covered by retail and relocation tests.
                def materialize(output):
                    output.mkdir()
                    for name in ('unit_0000.cpp', 'units.hpp'):
                        shutil.copy2(raw / name, output / name)
                    (output / 'at1-native-compilation.json').write_text('{"fixture_compilation": true}\n')
                return SimpleNamespace(write=materialize, stages={})
            helpers=ci.build_helpers()
            with mock.patch.object(sys,'path',[str(ROOT/'tools'),*sys.path]):
                import build_windows
                import package_port
                import build_vulkan
                with mock.patch.object(build_vulkan,'build',return_value=root/'vulkan.a') as renderer, \
                        mock.patch.object(ci,'run',side_effect=invoke), \
                        mock.patch.object(build_windows,'compile_native_sources',side_effect=compile_boundary), \
                        mock.patch.object(build_windows,'bootstrap_entries',return_value={}), \
                        mock.patch('windows_toolchain.pe_imports', return_value={}), \
                        mock.patch.dict('os.environ',{}):
                    results=[];players=[]
                    for number in range(3):
                        if number==2:game_text[0]='int changed_game;\n'
                        work=root/f'work{number}';work.mkdir()
                        out=root/f'output{number}';(out/'notices').mkdir(parents=True)
                        cache={'notice_packages':0}
                        with helpers.Workspace(root/'cache',{'fixture':'ci'}) as workspace:
                            result=ci.compile_and_package(src,work,out,root/'boot.elf','0'*40,
                                sdk,workspace,7,{},cache)
                            results.append(result);players.append((out/'ArTonelico.exe').read_text())
                            self.assertEqual((out/'SDL2.dll').read_text(),'dll')
                            self.assertEqual((out/'notices/runtime-LICENSE.txt').read_text(),'runtime license')
                            self.assertEqual((out/'notices/ipu-NOTICE.txt').read_text(),'ipu notice')
                            self.assertEqual(result['files']['notices/stb_truetype-LICENSE.txt'],
                                             package_port.CAPTION_RASTERIZER_NOTICE_SHA256)
                    self.assertEqual(players,['int game;\n','int game;\n','int changed_game;\n'])
                    self.assertFalse(results[0]['build_cache']['workspace_reused'])
                    self.assertTrue(results[1]['build_cache']['workspace_reused'])
                    self.assertEqual([r['build_cache']['translation']['mode'] for r in results],
                                     ['miss','hit','miss'])
                    self.assertEqual(sum(args[0].endswith('eerecomp.exe') for args in commands),2)
                    self.assertEqual(results[1]['build_cache']['runtime_sources']['copied'],0)
                    self.assertEqual(results[1]['build_cache']['native_sources']['copied'],0)
                    self.assertEqual(results[1]['build_cache']['generated_sources']['copied'],0)
                    builds=[args for args in commands if '--build' in args]
                    self.assertTrue(builds)
                    self.assertEqual([call.kwargs['jobs'] for call in renderer.call_args_list], [6, 6, 6])
                    self.assertTrue(all('vulkan_wait' in r['timings_seconds'] for r in results))
                    self.assertTrue(all(args[args.index('--parallel')+1]=='7' for args in builds))
                    for result in results:
                        self.assertEqual(result['source_sha'],'0'*40)
                        self.assertEqual(result['native_compilation']['stages'], [])
                        self.assertEqual(len(result['native_compilation']['receipt_sha256']), 64)
                        self.assertTrue(result['timings_seconds'])
                        self.assertTrue(all(value>=0 for value in result['timings_seconds'].values()))

if __name__=='__main__':unittest.main()
