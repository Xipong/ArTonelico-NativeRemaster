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
ROOT=Path(__file__).resolve().parents[1]
spec=importlib.util.spec_from_file_location('ci_windows_runtime',ROOT/'tools/ci_windows_runtime.py')
ci=importlib.util.module_from_spec(spec);spec.loader.exec_module(ci)
class WindowsRuntimeCI(unittest.TestCase):
    def test_checked_out_native_sources_match_build_inventory(self):
        # Validate the actual checked-out canonical files and staged mirrors.
        # This is source/preflight coverage, not a Windows compile or game run.
        spec=importlib.util.spec_from_file_location('ci_native_source_preflight',ROOT/'tools/build_windows.py')
        assert spec is not None and spec.loader is not None
        builder=importlib.util.module_from_spec(spec);spec.loader.exec_module(builder)
        sources=builder.validate_native_sources(ROOT/'upstream/runtime',ui_text_hooks=True,
            name_text_hooks=True,battle_pointer_hooks=True,texture_label_hooks=True)
        self.assertTrue(sources)

    def test_dependencies(self):
        self.assertEqual(len(ci.DEPS),5)
        for url,sha in ci.DEPS.values():
            self.assertTrue(url.startswith('https://github.com/'))
            self.assertNotIn('/latest/',url)
            self.assertRegex(sha,r'^[a-f0-9]{64}$')
    def test_official_sdl_cmake_filename(self):
        # Verified against the SHA-pinned SDL2 2.32.10 MinGW ZIP, not guessed
        # from CMake's other accepted package configuration naming convention.
        source=(ROOT/'tools/ci_windows_runtime.py').read_text()
        self.assertIn("sdl2-config.cmake",source)
        self.assertNotIn("SDL2Config.cmake",source)
    def test_windows_checkout_preserves_reviewed_bytes(self):
        workflow=(ROOT/'.github/workflows/windows-runtime.yml').read_text()
        self.assertLess(workflow.index('git config --global core.autocrlf false'),workflow.index('uses: actions/checkout@'))
        self.assertLess(workflow.index('git config --global core.eol lf'),workflow.index('uses: actions/checkout@'))
    def test_artifact_allowlist(self):
        with tempfile.TemporaryDirectory() as d:
            root=Path(d);(root/'ArTonelico.exe').write_bytes(b'MZ')
            self.assertEqual(list(ci.inventory(root)),['ArTonelico.exe'])
            for name in ['boot.elf','disc.at1pak','menu.at1labels','Rodin.otf','game.cpp','libps2game.a','unknown.dll']:
                p=root/name;p.write_bytes(b'private')
                with self.assertRaises(ValueError):ci.inventory(root)
                p.unlink()
    def test_archive_path_guards(self):
        for name in ['../escape','C:/escape','/escape','safe/../../escape']:
            with tempfile.TemporaryDirectory() as d:
                p=Path(d)/'bad.zip'
                with zipfile.ZipFile(p,'w') as z:z.writestr(name,b'x')
                with self.assertRaises(ValueError):ci.unpack(p,Path(d)/'out')
    def test_manual_private_read_only(self):
        workflow=(ROOT/'.github/workflows/windows-runtime.yml').read_text()
        for text in ['workflow_dispatch:','contents: read','github.event.repository.private','persist-credentials: false','retention-days: 7','cancel-in-progress: false']:
            self.assertIn(text,workflow)
        for text in ['pull_request_target:','contents: write','secrets.',' gh release ',' push:']:
            self.assertNotIn(text,workflow)


class SDKCache(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory();self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name);self.downloads=[]
        files={
            'llvm':['llvm-mingw-20260616-ucrt-x86_64/bin/clang++.exe'],
            'cmake':['cmake-3.31.8-windows-x86_64/bin/cmake.exe'],
            'ninja':['ninja.exe'],
            'sdl':['SDL2-2.32.10/x86_64-w64-mingw32/bin/SDL2.dll',
                   'SDL2-2.32.10/x86_64-w64-mingw32/include/SDL2/SDL.h',
                   'SDL2-2.32.10/x86_64-w64-mingw32/lib/cmake/SDL2/sdl2-config.cmake'],
            'wgpu':['lib/libwgpu_native.a','include/webgpu/webgpu.h'],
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
        self.assertFalse(hit);self.assertEqual(len(self.downloads),5)
        stamp=paths['cc'].stat().st_mtime_ns
        self.downloads.clear()
        _,hit=ci.prepare_dependencies(root,self.download)
        self.assertTrue(hit);self.assertEqual(self.downloads,[])
        self.assertEqual(paths['cc'].stat().st_mtime_ns,stamp)

    def test_missing_sdk_file_reinstalls_instead_of_using_partial_cache(self):
        root=self.root/'sdk'
        paths,_=ci.prepare_dependencies(root,self.download)
        paths['cc'].unlink();self.downloads.clear()
        _,hit=ci.prepare_dependencies(root,self.download)
        self.assertFalse(hit);self.assertEqual(len(self.downloads),5)
        self.assertTrue(paths['cc'].is_file())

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


class CIWorkspaceIntegration(unittest.TestCase):
    """Exercise the actual driver staging and invocation path without Windows."""
    def test_fresh_runs_reuse_stable_sources_and_separate_ninja_graphs(self):
        with tempfile.TemporaryDirectory() as directory:
            root=Path(directory);src=root/'checkout';src.mkdir()
            def write(path,content):
                path.parent.mkdir(parents=True,exist_ok=True);path.write_text(content)
            write(src/'upstream/runtime/host/main.cpp','int main() {}\n')
            write(src/'upstream/runtime/LICENSE','runtime license')
            write(src/'upstream/runtime/runtime/src/ipu/NOTICE','ipu notice')
            write(src/'native/port_launcher.cpp','int launcher;\n')
            write(src/'licenses/project.txt','project license')
            subprocess.run(['git','init','-q',src],check=True)
            subprocess.run(['git','-C',src,'add','.'],check=True)
            subprocess.run(['git','-C',src,'-c','user.name=Fixture','-c','user.email=fixture@example.invalid',
                            'commit','-qm','fixture'],check=True)
            sdk=ci.sdk_paths(root/'sdk')
            for name in ('cc','cmake','ninja'):write(sdk[name],'tool')
            write(sdk['sdl']/'bin/SDL2.dll','dll')
            write(sdk['sdl']/'include/SDL2/SDL.h','SDL license')
            write(root/'boot.elf','ELF fixture')
            commands=[];game_text=['int game;\n']
            def invoke(*args,**kwargs):
                args=[str(value) for value in args];commands.append(args)
                if args[0]==str(sdk['cmake']):
                    if '-B' in args:
                        build=Path(args[args.index('-B')+1]);runtime=Path(args[args.index('-S')+1])
                        write(build/'build.ninja','retained graph')
                        write(build/'compile_commands.json',json.dumps([{
                            'file':str(runtime/'host/main.cpp'),
                            'command':'clang++ -DPS2_GPU -DPS2_WINDOW -DAT1_EMBEDDED_PLAYER'}]))
                    else:
                        build=Path(args[args.index('--build')+1]);target=args[args.index('--target')+1]
                        write(build/(target+'.exe'),'fixture binary')
                elif args[0].endswith('eerecomp.exe'):
                    write(Path(args[args.index('--out')+1])/'unit.cpp',game_text[0])
                return SimpleNamespace(stdout='--game-data --render-percent',returncode=0)
            helpers=ci.build_helpers()
            with mock.patch.object(sys,'path',[str(ROOT/'tools'),*sys.path]):
                import build_windows
                import package_port
                with mock.patch.object(ci,'run',side_effect=invoke), \
                        mock.patch.object(build_windows,'NATIVE_TRANSFORMS',()), \
                        mock.patch.object(build_windows,'bootstrap_entries',return_value={}), \
                        mock.patch.object(package_port,'pe_imports',return_value={}), \
                        mock.patch.dict('os.environ',{}):
                    results=[];generated=[]
                    for number in range(3):
                        if number==2:game_text[0]='int changed_game;\n'
                        work=root/f'work{number}';work.mkdir()
                        out=root/f'output{number}';(out/'notices').mkdir(parents=True)
                        cache={'notice_packages':0}
                        with helpers.Workspace(root/'cache',{'fixture':'ci'}) as workspace:
                            result=ci.compile_and_package(src,work,out,root/'boot.elf','0'*40,
                                sdk,workspace,7,{},cache)
                            results.append(result);generated.append(workspace.generated)
                    self.assertEqual(generated,[generated[0]]*3)
                    self.assertFalse(results[0]['build_cache']['workspace_reused'])
                    self.assertTrue(results[1]['build_cache']['workspace_reused'])
                    self.assertEqual(results[1]['build_cache']['runtime_sources']['copied'],0)
                    self.assertEqual(results[1]['build_cache']['native_sources']['copied'],0)
                    self.assertEqual(results[1]['build_cache']['generated_sources']['copied'],0)
                    self.assertEqual(results[2]['build_cache']['generated_sources']['copied'],1)
                    configs=[args for args in commands if '-B' in args]
                    player_configs=[args for args in configs if args[-1]!='-DPS2_GENERATED=']
                    translator_configs=[args for args in configs if args[-1]=='-DPS2_GENERATED=']
                    self.assertEqual(len(player_configs),3)
                    self.assertEqual(len(translator_configs),3)
                    self.assertTrue(all(args[-1]==f'-DPS2_GENERATED={generated[0]}' for args in player_configs))
                    self.assertTrue(all(Path(args[args.index('-B')+1]).name=='translator-build'
                                        for args in translator_configs))
                    builds=[args for args in commands if '--build' in args]
                    self.assertTrue(all(args[-2:]==['--parallel','7'] for args in builds))
                    for result in results:
                        self.assertEqual(result['source_sha'],'0'*40)
                        self.assertTrue({'source_sync','translator','generation','compile','package'}
                                        <=set(result['timings_seconds']))

    def test_actions_restores_previous_commit_cache_and_saves_new_run_key(self):
        workflow=(ROOT/'.github/workflows/windows-runtime.yml').read_text()
        self.assertIn('restore-keys:',workflow)
        self.assertIn('${{ inputs.source_sha }}-${{ github.run_id }}-${{ github.run_attempt }}',workflow)
        self.assertIn('${{ runner.temp }}/at1-cache/builds',workflow)
        self.assertIn('--no-build-cache',workflow)
        self.assertNotIn("--parallel','2'",(ROOT/'tools/ci_windows_runtime.py').read_text())
if __name__=='__main__':unittest.main()
