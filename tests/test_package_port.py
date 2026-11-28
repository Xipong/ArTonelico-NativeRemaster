#!/usr/bin/env python3
"""Real exporter seam, tiny invented files/PE images/Git repos; never runs a game."""
from __future__ import annotations

import configparser
import errno
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

PROJECT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('package_port', PROJECT / 'tools/package_port.py')
port = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(port)

# Retired GS fixtures are retained only to prove archive exclusion.
GS_ROOT = 'third_party/src/pcsx2gs/'
GS_RESOURCES = (
    'resources/README.md', 'resources/fonts/Roboto-Regular.ttf', 'resources/fonts/Roboto-Regular-copyright',
    'resources/shaders/common/ffx_a.h', 'resources/shaders/common/ffx_cas.h', 'resources/shaders/common/fxaa.fx',
    *('resources/shaders/dx11/' + n for n in ('cas.hlsl', 'convert.fx', 'imgui.fx', 'interlace.fx', 'merge.fx',
                                            'msaa_depth_resolve.fx', 'present.fx', 'shadeboost.fx', 'tfx.fx')),
)

# Independent public/export inventory: do not let an omitted production map
# entry silently shrink the positive SOURCE or producer-stamp expectations.
HD_SOURCES = {
    'upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.hpp': 'runtime/src/gs/gpu/at1_hd_textures.hpp',
    'upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp': 'runtime/src/gs/gpu/at1_hd_textures.cpp',
    'upstream/runtime/runtime/src/gs/gpu/at1_hd_gpu.inc': 'runtime/src/gs/gpu/at1_hd_gpu.inc',
    'upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h': 'runtime/src/gs/gpu/at1_hd_xxhash.h',
    'upstream/runtime/runtime/src/gs/gpu/at1_dds.hpp': 'runtime/src/gs/gpu/at1_dds.hpp',
    'upstream/runtime/runtime/src/gs/gpu/at1_dds_file.hpp': 'runtime/src/gs/gpu/at1_dds_file.hpp',
    'upstream/runtime/runtime/src/gs/gpu/pcsx2_replacement_key.hpp': 'runtime/src/gs/gpu/pcsx2_replacement_key.hpp',
    'upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp': 'runtime/src/gs/gpu/replacement_stream.hpp',
    'upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl': 'runtime/src/gs/gpu/hwdraw.wgsl',
}
HD_SAMPLING = 'upstream/runtime/runtime/src/gs/gpu/hwdraw.wgsl'
HD_SHADER = 'runtime/src/gs/gpu/hwdraw.wgsl'
HD_NOTICE = 'licenses/runtime/xxhash-LICENSE.txt'


def put(root, name, data):
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data.encode() if isinstance(data, str) else data)
    return path


def json_put(root, name, data):
    return put(root, name, json.dumps(data, indent=2) + '\n')


def rebind_archive_runtime(manifest):
    """Rehash forged source claims so semantic inventory gates still get tested."""
    identity = manifest['provenance']['runtime_source']
    identity['modified_files'] = {name: identity['source_files'][name] for name in identity['modified_files']
                                  if name in identity['source_files']}
    snapshot = {'format': identity['binding_format'], 'base_revision': identity['revision'],
                'root_prefix': identity['root_prefix'], 'files': identity['source_files'],
                'diff_sha256': identity['diff_sha256']}
    identity['manifest_sha256'] = hashlib.sha256(json.dumps(snapshot, sort_keys=True, ensure_ascii=False,
                                                          separators=(',', ':')).encode()).hexdigest()


def image(imports=(), delayed=()):
    """Small structurally valid x64 PE with real (not mocked) import directories."""
    data = bytearray(0x1200)
    data[:2] = b'MZ'
    struct.pack_into('<I', data, 0x3c, 0x80)
    data[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<HH', data, 0x84, 0x8664, 1)
    struct.pack_into('<H', data, 0x94, 240)
    opt = 0x98
    struct.pack_into('<H', data, opt, 0x20b)
    struct.pack_into('<H', data, opt + 68, 2)
    struct.pack_into('<I', data, opt + 108, 16)
    section = opt + 240
    data[section:section + 8] = b'.rdata\0\0'
    struct.pack_into('<4I', data, section + 8, 0x1000, 0x1000, 0x1000, 0x200)
    name_at = 0x800
    for index, deps, start, width in [(1, imports, 0x300, 20), (13, delayed, 0x500, 32)]:
        if not deps:
            continue
        struct.pack_into('<II', data, opt + 112 + index * 8, start - 0x200 + 0x1000, (len(deps) + 1) * width)
        for i, dep in enumerate(deps):
            rva = name_at - 0x200 + 0x1000
            fields = [1, rva, 0, 0, 0, 0, 0, 0] if width == 32 else [0, 0, 0, rva, 0]
            struct.pack_into('<' + 'I' * len(fields), data, start + i * width, *fields)
            encoded = dep.encode('ascii') + b'\0'
            data[name_at:name_at + len(encoded)] = encoded
            name_at += len(encoded)
    return bytes(data)


class ExportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Bind the same Git selected by the caller, without searching a long
        # PATH (including Windows mounts on WSL) for every source inspection.
        git = shutil.which('git')
        if git is None:
            raise FileNotFoundError('package fixtures require Git')
        cls.enterClassContext(mock.patch.dict(os.environ, PATH=str(Path(git).parent) + os.pathsep + os.environ['PATH']))
        # Build and bind the two Git repositories and the native profile once.
        # Move them offline: a case must not be able to use a stale receipt path
        # to read or mutate the original generated tree.
        seed = cls()
        cls.addClassCleanup(seed.doCleanups)
        seed.setUp()
        template = seed.root.with_name(seed.root.name + ' template')
        seed.root.rename(template)
        cls.addClassCleanup(shutil.rmtree, template)
        cls._template = template
        cls.addClassCleanup(delattr, cls, '_template')

    def setUp(self):
        if not os.environ.get('AGENT_RUN_DIR'):
            self.fail('run this suite through agent-storage')
        self.temp = tempfile.TemporaryDirectory(prefix='port seam ', dir=os.environ['AGENT_RUN_DIR'])
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.project = self.root / 'project'
        self.runtime = self.root / 'runtime source'
        self.gs = self.root / 'GS source'
        self.nb = self.root / 'native build'
        self.gb = self.root / 'GS build'
        self.lb = self.root / 'launcher build'
        self.mingw = self.root / 'mingw'
        self.sdl = self.root / 'sdl'
        self.notices = self.root / 'wgpu notices'
        self.destination = self.root / 'new player.zip'
        self.ru_inputs = [self.root / 'private RU inputs' / Path(name).name
                          for _, name, _, _ in port.RU_PACKAGES]
        template = getattr(type(self), '_template', None)
        if template is not None:
            # Independent files (including .git), not hardlinks. Tests modify
            # sources, commit, unlink DLLs, and corrupt receipts in place.
            shutil.copytree(template, self.root, dirs_exist_ok=True)
            self.native_receipt = json.loads((self.nb / 'build-receipt.json').read_bytes())
            self.gs_receipt = json.loads((self.gb / 'build-receipt.json').read_bytes())
            self.launcher_receipt = json.loads((self.lb / 'launcher-build.json').read_bytes())
            self.runtime_identity = self.native_receipt['runtime_source']
            self.gs_identity = self.gs_receipt['source_binding']
            generated = self.root / Path(self.native_receipt['generated']).name
            self.native_receipt['generated'] = str(generated)
            for mode, filename in port.build_helper().NATIVE_TRANSFORMS:
                self.native_receipt[mode + '_hooks']['receipt']['path'] = str(generated / filename)
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            self.complete_native_profile = True
            return
        self.project.mkdir()
        for name in port.READER_FILES:
            put(self.project, name, 'reader\n')
        put(self.project, 'config/launcher-defaults.ini', '[launcher]\ntextures=\nlanguage=japanese\ntext_package=\nui_text_package=\nprofile=desktop-fhd\nuser_data=user-data\n')
        for name in ['tools/package_port.py', 'tools/build_windows.py', 'tools/instrument_text_units.py',
                     'native/port_launcher.cpp']:
            put(self.project, name, 'original owned source\n')
        catalog = json.loads((PROJECT / 'assets/fonts/profiles.json').read_bytes())
        for row in catalog['profiles']:
            for key, pin in [('file', 'sha256'), ('license_file', 'license_sha256')]:
                row[pin] = port.digest(put(self.project, row[key], 'invented fixture ' + row[key]))
            if 'copyright_file' in row:
                put(self.project, row['copyright_file'], 'invented font notice')
        json_put(self.project, 'assets/fonts/profiles.json', catalog)
        for root in [self.runtime, self.gs]:
            root.mkdir()
            self.git(root, 'init', '-q')
        put(self.runtime, 'LICENSE', 'invented runtime license')
        put(self.runtime, 'runtime/src/ipu/NOTICE', 'invented IPU notice')
        put(self.runtime, 'runtime/src/gs/pcsx2gs_api.h', 'invented API\n')
        put(self.runtime, 'CMakeLists.txt', '# base runtime\n')
        put(self.gs, 'LICENSE', 'invented GS license')
        put(self.gs, GS_ROOT + 'pcsx2/COPYING.GPLv3', 'invented GPL license')
        put(self.gs, GS_ROOT + 'pcsx2-gs/CMakeLists.txt', '# relative sibling build\n')
        put(self.gs, GS_ROOT + 'pcsx2-gs/include/pcsx2gs_api.h', 'invented API\n')
        put(self.gs, GS_ROOT + 'pcsx2-gs/compat/Bridge.cpp', 'GSopen(options, GSRendererType::DX11, g_regs, vsync, false);\n')
        for name in GS_RESOURCES:
            put(self.gs, GS_ROOT + 'pcsx2-gs/' + name, 'invented resource ' + name)
            put(self.gb, name, 'invented resource ' + name)
        put(self.gs, GS_ROOT + 'pcsx2-gs/shadercache/do-not-ship.bin', b'private other-game cache')
        for root in [self.runtime, self.gs]:
            self.git(root, 'add', '.')
            self.git(root, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'base')
        put(self.runtime, 'CMakeLists.txt', '# patched runtime\n')
        for name in port.EMBEDDED_ENTRY_SOURCES:
            put(self.project, name, '// disc.at1layout' if name == 'native/port_launcher.cpp' else '// fixture')
        put(self.runtime, 'host/at1_player_settings.hpp', '// fixture')
        put(self.runtime, 'host/settings.hpp', '// fixture')
        put(self.runtime, 'host/quickmenu.hpp', '// fixture')
        for name in (*port.TEXT_NATIVE_FILES, *port.RU_NATIVE_FILES):
            public = 'native/' + name
            put(self.project, public, 'invented native ' + name)
            staged = port.runtime_native_path(name)
            if public != staged:
                put(self.runtime, staged, 'invented native ' + name)
        with (self.gs / (GS_ROOT + 'pcsx2-gs/compat/Bridge.cpp')).open('a') as stream:
            stream.write('// patched portable\n')
        self.runtime_identity = self.bind_source(self.runtime, 'runtime-text-binding')
        self.gs_identity = self.bind_source(self.gs, 'gs-portable-source-binding')
        put(self.nb, 'ArTonelico.exe', image(['SDL2.dll', 'KERNEL32.dll']))
        put(self.nb, 'SDL2.dll', image(['USER32.dll']))
        put(self.nb, 'libc++.dll', image(['libunwind.dll']))
        put(self.nb, 'libunwind.dll', image(['KERNEL32.dll']))
        put(self.nb, 'libwinpthread-1.dll', image(['api-ms-win-crt-stdio-l1-1-0.dll']))
        put(self.gb, 'pcsx2gs.dll', image(['d3d11.dll', 'D3DCOMPILER_47.dll'], ['dxcompiler.dll']))
        put(self.gb, 'pcsx2gs.pdb', 'debug-not-for-export')
        put(self.lb, 'ArTonelicoLauncher.exe', image(['bcrypt.dll']))
        self.native_receipt = {'status': 'built', 'platform': 'windows-x64',
                               'runtime_revision': self.runtime_identity['revision'], 'runtime_source': self.runtime_identity,
                               'elf_sha256': port.RESOURCE_ELF_SHA, 'build_profile': 'at1-native-pc-v1',
                               'entrypoint': dict(port.EMBEDDED_PLAYER_ENTRY),
                               'entrypoint_game_data': {'magic': 'AT1LAY01', 'requires': ['boot.elf', 'disc.at1layout']},
                               'entrypoint_source_files': {n: port.digest(self.project / n) for n in port.EMBEDDED_ENTRY_SOURCES},
                               'canonical_native_sources': {'native/at1_player_settings.hpp': port.digest(self.project / 'native/at1_player_settings.hpp')}, 'payload': {n: port.binding(self.nb / n) for n in port.RUNTIME_FILES},
                               'build_driver': {'path': '/historical/build_windows.py', **port.binding(self.project / 'tools/build_windows.py')},
                               'text_hooks': {'script': {'path': '/historical/instrument_text_units.py', **port.binding(self.project / 'tools/instrument_text_units.py')}}}
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.gs_receipt = {'status': 'built', 'source_revision': self.gs_identity['revision'], 'source_binding': self.gs_identity,
                           'crt_linkage': 'static', 'api_header_sha256': port.digest(self.gs / (GS_ROOT + 'pcsx2-gs/include/pcsx2gs_api.h')),
                           'payload': {n: port.binding(self.gb / n) for n in ('pcsx2gs.dll', 'pcsx2gs.pdb', *GS_RESOURCES)}}
        json_put(self.gb, 'build-receipt.json', self.gs_receipt)
        self.launcher_receipt = {'artifact': {'name': 'ArTonelicoLauncher.exe', 'machine': 'x64', 'bytes': (self.lb / 'ArTonelicoLauncher.exe').stat().st_size,
                                             'sha256': port.digest(self.lb / 'ArTonelicoLauncher.exe')},
                                 'source_files': {n: port.digest(self.project / n) for n in ('native/port_launcher.cpp',
                                                                                           'config/launcher-defaults.ini')},
                                 'accepted_boot2': 'SLPS_256.04', 'accepted_elf_sha256': 'a' * 64}
        json_put(self.lb, 'launcher-build.json', self.launcher_receipt)
        for name in ('LICENSE.TXT', 'x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt',
                     'x86_64-w64-mingw32/share/mingw32/COPYING.winpthreads.txt'):
            put(self.mingw, name, 'invented SDK license')
        put(self.sdl, 'include/SDL2/SDL.h', 'invented SDL license')
        for name in ('LICENSE.MIT', 'LICENSE.APACHE', 'NOTICE'):
            put(self.notices, name, 'invented reviewed wgpu license/notice fixture')
        for path, (_, _, magic, _) in zip(self.ru_inputs, port.RU_PACKAGES):
            # These fixtures prove ZIP mechanics only, not package semantics.
            put(path.parent, path.name, magic + b'invented source/translation')
        from native_package_profile_fixture import install
        install(self, port, PROJECT, put, json_put)

    def git(self, root, *args):
        return subprocess.check_output(['git', '-c', 'init.defaultBranch=fixture', '-C', str(root), *args], stderr=subprocess.PIPE)

    def bind_source(self, root, label):
        helper = port.build_helper().source_tree_binding()
        snapshot = helper.capture(root)
        json_put(self.project, 'config/' + label + '.json', snapshot)
        return helper.validate(root, snapshot)

    def rebind_runtime_receipt(self):
        """Refresh Git/source evidence, never silently refresh feature stamps."""
        self.runtime_identity = self.bind_source(self.runtime, 'runtime-text-binding')
        self.native_receipt['runtime_revision'] = self.runtime_identity['revision']
        self.native_receipt['runtime_source'] = self.runtime_identity
        json_put(self.nb, 'build-receipt.json', self.native_receipt)

    def hd_stamp(self):
        return {'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-wgpu',
                'source_files': {name: port.digest(self.project / name)
                                 for name in HD_SOURCES}}

    def hd_sources(self):
        """The shared fixture already stages the complete current profile."""
        self.assertTrue(self.complete_native_profile)

    def call(self, *extra, source=False, success=True):
        command = [sys.executable, '-B', str(PROJECT / 'tools/package_port.py'), '--source-only' if source else '--player',
                   '--project', str(self.project), '--runtime-source', str(self.runtime),
                   '--runtime-binding', str(self.project / 'config/runtime-text-binding.json'),
                   '--destination', str(self.destination)]
        if not source:
            for flag, value in [('runtime-build', self.nb),
                                ('mingw-root', self.mingw), ('sdl-root', self.sdl), ('wgpu-notices', self.notices)]:
                command += ['--' + flag, str(value)]
        process = subprocess.run(command + list(extra), capture_output=True, text=True)
        self.assertEqual(process.returncode, 0 if success else 2, (process.stdout, process.stderr))
        return json.loads(process.stdout)

    def refused(self, fragment, **kwargs):
        before = self.destination.read_bytes() if self.destination.exists() else None
        result = self.call(success=False, **kwargs)
        self.assertIn(fragment, result['error'])
        self.assertEqual(self.destination.read_bytes() if self.destination.exists() else None, before)

    def ru_flags(self):
        return [part for (key, *_), path in zip(port.RU_PACKAGES, self.ru_inputs)
                for part in ('--' + key.replace('_', '-'), str(path))]

    def rewrite_archive(self, changes, manifest_change=None):
        """Rewrite membership AND its manifest to exercise policy, not old hashes."""
        replacement = self.root / 'rewritten.zip'
        with zipfile.ZipFile(self.destination) as original:
            files = {n: original.read(n) for n in original.namelist()}
        manifest = json.loads(files.pop('package-manifest.json'))
        for name, data in changes.items():
            if data is None:
                files.pop(name)
                del manifest['files'][name]
            else:
                files[name] = data
                manifest['files'][name] = {'size': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
        if manifest_change is not None:
            manifest_change(manifest)
        with zipfile.ZipFile(replacement, 'w') as changed:
            for name, data in files.items():
                changed.writestr(name, data)
            changed.writestr('package-manifest.json', json.dumps(manifest))
        return replacement

    def test_player_real_cli_exact_inventory_receipts_and_no_unpack(self):
        before = {p.relative_to(self.root).as_posix() for p in self.root.rglob('*')}
        result = self.call()
        self.assertEqual(result['status'], 'exported')
        self.assertTrue(result['membership_crc_sha256_verified'])
        self.assertFalse(result['game_launched'])
        self.assertEqual(result['provenance']['producer_receipts']['runtime'], port.binding(self.nb / 'build-receipt.json'))
        self.assertEqual({p.relative_to(self.root).as_posix() for p in self.root.rglob('*')} - before, {self.destination.name})
        with zipfile.ZipFile(self.destination) as archive:
            names = set(archive.namelist())
            self.assertTrue({*port.RUNTIME_FILES, *self.native_receipt['font_assets'], 'NOTICES.md'} <= names)
            self.assertNotIn('gs/pcsx2gs.pdb', names)
            self.assertFalse(any(Path(n).suffix.lower() in {'.at1ru', '.at1ui'} for n in names))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['dependencies']['ArTonelico.exe']['resolutions']['imports:sdl2.dll'], 'SDL2.dll')
            self.assertFalse(any(n.startswith('gs/') for n in names))
            self.assertNotIn('ArTonelicoLauncher.exe', names)
            self.assertNotIn('/historical/', archive.read('package-manifest.json').decode())
        verified = subprocess.run([sys.executable, '-B', str(PROJECT / 'tools/package_port.py'), '--verify', str(self.destination)], capture_output=True, text=True)
        self.assertEqual(verified.returncode, 0, verified.stdout + verified.stderr)
        self.assertEqual(json.loads(verified.stdout)['sha256'], result['sha256'])

    def test_new_desktop_script_bindings_cannot_drift(self):
        for mode in ('dialogue_pointer', 'recipe_pointer', 'ui_text'):
            with self.subTest(mode=mode):
                original_hook = self.native_receipt[mode + '_hooks']
                original_script = (self.project / ('tools/instrument_' + mode + '_units.py')).read_bytes()
                path = put(self.project, 'tools/instrument_' + mode + '_units.py', 'original adapter\n')
                self.native_receipt[mode + '_hooks'] = {'script': {'path': '/history/' + path.name, **port.binding(path)}}
                json_put(self.nb, 'build-receipt.json', self.native_receipt)
                path.write_text('changed adapter\n')
                self.refused(path.name)
                self.native_receipt[mode + '_hooks'] = original_hook
                put(self.project, 'tools/instrument_' + mode + '_units.py', original_script)

    def test_desktop_canonical_module_drift_refused_for_source_export(self):
        for ext, sub in (('.hpp', 'include'), ('.cpp', 'src')):
            put(self.project, 'native/at1_desktop_pointer' + ext, 'reviewed adapter\n')
            put(self.runtime, 'runtime/' + sub + '/at1_desktop_pointer' + ext, 'reviewed adapter\n')
        self.bind_source(self.runtime, 'runtime-text-binding')
        (self.project/'native/at1_desktop_pointer.cpp').write_text('changed canonical adapter\n')
        self.refused('canonical native/runtime source mismatch', source=True)

    def test_source_ui_layout_requires_authoring_inputs_and_matching_headers(self):
        self.call(source=True)
        helper=port.build_helper().ui_layout_tools()
        with zipfile.ZipFile(self.destination) as archive:
            self.assertTrue({helper.PROFILE,'tools/ui_layout.py',*helper.HEADERS} <= set(archive.namelist()))
            expected=helper.render_header(json.loads(archive.read(helper.PROFILE))).encode()
            for member in helper.HEADERS:
                self.assertEqual(archive.read(member),expected)
        for member in (helper.PROFILE,'tools/ui_layout.py'):
            with self.subTest(missing=member):
                replacement=self.rewrite_archive({member:None})
                with self.assertRaisesRegex(ValueError,'required archive inventory missing') as caught:
                    port.verify_archive(replacement)
                self.assertIn(member,str(caught.exception))

    def test_source_ui_layout_rejects_rehashed_profile_or_header_drift(self):
        self.call(source=True)
        helper=port.build_helper().ui_layout_tools()
        profile=json.loads((self.project/helper.PROFILE).read_bytes())
        profile['placements']['field.encounter']['offset_x']=24
        # The verifier uses its local trusted helper, not executable bytes from
        # the archive, even when the archive advertises a different generator.
        replacement=self.rewrite_archive({helper.PROFILE:json.dumps(profile).encode(),
            'tools/ui_layout.py':b'raise RuntimeError("archive helper must never execute")\n'})
        with self.assertRaisesRegex(ValueError,'archive UI layout generated header mismatch'):
            port.verify_archive(replacement)
        header=helper.render_header(profile).encode();sha=hashlib.sha256(header).hexdigest()
        public,member=helper.HEADERS;staged=member.removeprefix('upstream/runtime/')
        def rebind(manifest):
            manifest['provenance']['canonical_native_sources'][public]=sha
            manifest['provenance']['runtime_source']['source_files'][staged]=sha
            rebind_archive_runtime(manifest)
        replacement=self.rewrite_archive({public:header,member:header},rebind)
        with self.assertRaisesRegex(ValueError,'archive UI layout generated header mismatch'):
            port.verify_archive(replacement)
        for content in (b'{"format":"at1-ui-layout-v1","format":"at1-ui-layout-v1"}',
                        b' '*(helper.MAX_BYTES+1)):
            with self.subTest(invalid_profile_bytes=len(content)):
                replacement=self.rewrite_archive({helper.PROFILE:content})
                with self.assertRaisesRegex(ValueError,'archive UI layout profile (?:invalid|size bound)'):
                    port.verify_archive(replacement)

    def test_missing_embedded_player_refused(self):
        (self.nb / 'ArTonelico.exe').unlink()
        self.refused('ArTonelico.exe')

    def test_tampered_font_refused(self):
        put(self.project, 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf', b'tampered')
        self.refused('font/license profile content drift')

    def test_missing_font_notice_refused(self):
        (self.project / 'assets/fonts/mplusrounded1c/NOTICE.txt').unlink()
        self.refused('NOTICE.txt')

    def test_changed_font_catalog_refuses_stale_player_producer(self):
        name = 'assets/fonts/profiles.json'
        doc = json.loads((self.project / name).read_bytes())
        doc['profiles'][0]['baseline_from_tile_top_px'] = 18
        json_put(self.project, name, doc)
        self.refused('font profile producer/canonical asset binding mismatch')

    def test_runtime_source_mismatch_refused(self):
        put(self.runtime, 'CMakeLists.txt', '# source changed after build')
        self.refused('source content drift')

    def test_launcher_source_mismatch_refused(self):
        put(self.project, 'native/port_launcher.cpp', '// source changed after launcher build')
        self.refused('launcher source binding drift')

    def test_project_native_and_runtime_mirror_drift_refused(self):
        put(self.project, 'native/at1_text_bootstrap.hpp', '// canonical copy changed')
        self.refused('canonical native/runtime source mismatch')

    def test_project_text_translation_unit_drift_refused(self):
        for name in ('at1_text_bootstrap.cpp', 'at1_text_overlay.cpp'):
            path = self.project / 'native' / name
            original = path.read_bytes()
            with self.subTest(name=name):
                path.write_bytes(original + b'// stale native producer')
                self.refused('complete native producer/source inventory mismatch')
                path.write_bytes(original)

    def test_single_owner_component_drift_refused(self):
        put(self.runtime, 'runtime/include/at1_battle_hud.hpp', '// runtime owner changed')
        self.refused('source content drift', source=True)

    def test_source_requires_mapping_helper_and_single_owner_sources(self):
        self.call(source=True)
        public = 'native/at1_fastboot.cpp'
        staged = 'upstream/runtime/runtime/include/at1_battle_hud.hpp'
        with zipfile.ZipFile(self.destination) as archive:
            self.assertTrue({'tools/native_sources.py', public, staged} <= set(archive.namelist()))
            self.assertNotIn('native/at1_battle_hud.hpp', archive.namelist())
            self.assertNotIn('upstream/runtime/runtime/src/at1_fastboot.cpp', archive.namelist())
            self.assertIn('native/at1_widescreen.cpp', archive.namelist())
            self.assertNotIn('upstream/runtime/runtime/src/at1_widescreen.cpp', archive.namelist())
        for member in (public, staged, 'native/at1_widescreen.cpp',
                       'native/at1_text_bootstrap.cpp', 'native/at1_text_overlay.cpp'):
            replacement = self.rewrite_archive({member: b'changed but rehashed'})
            with self.assertRaisesRegex(ValueError, 'archive (direct native|canonical native) source binding mismatch'):
                port.verify_archive(replacement)
        replacement = self.rewrite_archive({'tools/native_sources.py': None})
        with self.assertRaisesRegex(ValueError, 'required archive inventory missing'):
            port.verify_archive(replacement)

    def test_stale_receipt_with_new_valid_source_binding_refused(self):
        with (self.runtime / 'CMakeLists.txt').open('a') as stream:
            stream.write('\n# correctly rebound source, but old binary\n')
        self.bind_source(self.runtime, 'runtime-text-binding')
        self.refused('runtime receipt/source mismatch')

    def test_tampered_runtime_dll_refused(self):
        put(self.nb, 'SDL2.dll', b'changed DLL')
        self.refused('SDL2.dll content/receipt drift')

    def test_runtime_driver_edit_does_not_invalidate_built_payload(self):
        original = {k: self.native_receipt['build_driver'][k] for k in ('size', 'sha256')}
        put(self.project, 'tools/build_windows.py', '# changed build recipe')
        result = self.call()
        self.assertEqual(result['status'], 'exported')
        self.assertEqual(result['provenance']['project_build_inputs']['build_driver'], original)

    def test_desktop_transform_bindings_refuse_source_drift(self):
        for mode in ('widescreen', 'fastboot', 'pointer'):
            with self.subTest(mode=mode):
                original_hook = self.native_receipt[mode + '_hooks']
                original_script = (self.project / ('tools/instrument_' + mode + '_units.py')).read_bytes()
                name = 'tools/instrument_' + mode + '_units.py'
                source = put(self.project, name, 'bound transform source\n')
                self.native_receipt[mode + '_hooks'] = {'script': {'path': '/historical/' + source.name, **port.binding(source)}}
                json_put(self.nb, 'build-receipt.json', self.native_receipt)
                put(self.project, name, 'changed transform source\n')
                self.refused(name + ' content/receipt drift')
                self.native_receipt[mode + '_hooks'] = original_hook
                put(self.project, 'tools/instrument_' + mode + '_units.py', original_script)

    def test_existing_destination_preserved(self):
        put(self.root, self.destination.name, b'user existing archive')
        self.refused('refusing to overwrite')

    def test_receipt_traversal_rejected_before_read(self):
        self.native_receipt['payload']['../outside.dll'] = {'size': 1, 'sha256': '0' * 64}
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.refused('unsafe relative path')

    def test_source_binding_traversal_rejected(self):
        path = self.project / 'config/runtime-text-binding.json'
        data = json.loads(path.read_text())
        data['files']['../outside.cpp'] = '0' * 64
        json_put(self.project, 'config/runtime-text-binding.json', data)
        self.refused('unsafe/ambiguous source binding relative path', source=True)

    def test_payload_symlink_rejected(self):
        (self.nb / 'SDL2.dll').unlink()
        (self.nb / 'SDL2.dll').symlink_to(self.lb / 'ArTonelicoLauncher.exe')
        self.refused('symlink input refused')

    def test_unknown_runtime_dependency_refused_even_with_updated_payload_hash(self):
        put(self.nb, 'SDL2.dll', image(['unbundled-private-engine.dll']))
        self.native_receipt['payload']['SDL2.dll'] = port.binding(self.nb / 'SDL2.dll')
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.refused('unbundled runtime dependency')

    def test_invalid_pe_refused_even_with_updated_payload_hash(self):
        put(self.nb, 'SDL2.dll', b'not PE')
        self.native_receipt['payload']['SDL2.dll'] = port.binding(self.nb / 'SDL2.dll')
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.refused('PE dependency inventory failed')

    def test_portable_defaults_refuse_absolute_private_paths(self):
        put(self.project, 'config/launcher-defaults.ini', '[launcher]\ntext_source=C:\\private\\source\ntextures=\nprofile=desktop-fhd\nuser_data=user-data\n')
        self.refused('nonportable launcher default: text_source')

    def test_missing_wgpu_notices_is_explicit_blocker(self):
        (self.notices / 'NOTICE').unlink()
        self.refused('NOTICE')

    def test_check_is_read_only_and_reports_real_dependency_closure(self):
        before = {p.relative_to(self.root).as_posix() for p in self.root.rglob('*')}
        result = self.call('--check')
        self.assertFalse(result['archive_created'])
        self.assertEqual(result['status'], 'checked-only')
        self.assertEqual(result['dependencies']['libc++.dll']['imports'], ['libunwind.dll'])
        self.assertEqual({p.relative_to(self.root).as_posix() for p in self.root.rglob('*')}, before)

    def test_complete_slice_profile_refuses_source_or_receipt_downgrade(self):
        # The former dependency selector was test-only. Exercise the actual
        # SOURCE/PLAYER admission, including self-consistently removed hints.
        owners = {'at1_audio_codec.hpp': 'audio', 'at1_hse_source_adapter.hpp': 'resource',
                  'at1_resource_package.cpp': 'resource', 'at1_resource_file.hpp': 'resource',
                  'at1_resource_file.cpp': 'resource'}
        for source in (False, True):
            self.call(source=source)
            for name, mode in owners.items():
                public, staged = 'native/' + name, port.runtime_native_path(name)
                changes = {public: None} if source else {}
                if source and public != staged:
                    changes['upstream/runtime/' + staged] = None
                with self.subTest(source=source, member=public):
                    if source:
                        # Honest membership omission with the canonical pin retained.
                        replacement = self.rewrite_archive({public: None})
                        with self.assertRaisesRegex(ValueError, 'required archive inventory missing'):
                            port.verify_archive(replacement)

                    def erase_evidence(manifest):
                        p = manifest['provenance']
                        p['canonical_native_sources'].pop(public)
                        if public != staged:
                            p['runtime_source']['source_files'].pop(staged)
                            rebind_archive_runtime(manifest)
                        if not source:
                            p['native_slices'][mode]['adapter_sources'].pop(public, None)

                    replacement = self.rewrite_archive(changes, erase_evidence)
                    with self.assertRaisesRegex(ValueError, 'archive complete native source inventory mismatch'):
                        port.verify_archive(replacement)
            replacement = self.rewrite_archive({}, lambda m: m['provenance'].update(
                runtime_source={'modified_files': m['provenance']['runtime_source']['modified_files']}))
            with self.assertRaisesRegex(ValueError, '^complete current source-tree inventory required        for name in ['private/game.iso', 'generated/unit_0000.cpp', 'native/smoke.at1ovl',
                     'localization/workbook.json', 'localization/translation-workbook.xlsx', 'tools/libps2game.a',
                     'assets/original.evd', 'tests/__pycache__/test.pyc',
                     'localization/ru-opening/opening.at1ru', 'localization/ru-opening/basic-ui.at1ui',
                     'native/hidden.at1ru', 'config/hidden.at1ui', 'private/SLPS_256.04', 'private/RPK.BIN',
                     'localization/retail-catalog.json', 'localization/ru-opening/basic-ui-ru.source-bound.json',
                     'localization/ru-opening/delivery/opening-ru.compiled.json', 'generated/table.cpp']:
            put(self.project, name, b'must-not-ship')
        put(self.project, 'tools/probe_portable.py', '# future independent relocation probe\n')
        put(self.project, 'localization/RU_OPENING.md', '# Separate translation kit and user-owned ISO required\n')
        result = self.call(source=True)
        self.assertEqual(result['kind'], 'source')
        with zipfile.ZipFile(self.destination) as archive:
            names = set(archive.namelist())
            self.assertIn('tools/package_port.py', names)
            self.assertIn('tools/probe_portable.py', names)
            for name in ('at1_text_bootstrap.cpp', 'at1_text_overlay.cpp'):
                self.assertIn('native/' + name, names)
                self.assertNotIn('upstream/runtime/runtime/src/' + name, names)
            for name in port.RU_NATIVE_FILES:
                public, staged = 'native/' + name, port.runtime_native_path(name)
                self.assertIn(public, names)
                if public != staged:
                    self.assertIn('upstream/runtime/' + staged, names)
                else:
                    retired = port._NATIVE_SOURCES.native_mirrors(name)[public]
                    self.assertNotIn('upstream/runtime/' + retired, names)
            self.assertIn('localization/RU_OPENING.md', names)
            self.assertIn(b'separately supplied translation kit', archive.read('SOURCE-BUILD.md'))
            self.assertFalse(any(n.startswith('upstream/gs/') for n in names))
            self.assertNotIn('localization/workbook.json', names)
            self.assertFalse(any(Path(n).suffix in port.FORBIDDEN_SUFFIXES for n in names))
            self.assertFalse(any('/shadercache/' in n or n.startswith('private/') for n in names))
            self.assertEqual({n for n in names if n.startswith('localization/')},
                             {'localization/RU_OPENING.md', 'localization/README.md', port.PC_SETTINGS_TEXT_SAMPLE,
                              *port.CAMPAIGN_TARGETS, 'localization/ru-campaign/README.md'})

    def test_archive_path_traversal_refused(self):
        with zipfile.ZipFile(self.destination, 'w') as archive:
            archive.writestr('../escape', b'x')
        with self.assertRaisesRegex(ValueError, 'unsafe relative path'):
            port.verify_archive(self.destination)

    def test_archive_case_collision_refused(self):
        with zipfile.ZipFile(self.destination, 'w') as archive:
            archive.writestr('a.txt', b'x')
            archive.writestr('A.txt', b'x')
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            port.verify_archive(self.destination)

    def test_runtime_only_qmap_owner_in_source_and_player(self):
        staged = 'runtime/include/at1_qmap_atlas.hpp'
        for source in (True, False):
            with self.subTest(source=source):
                self.call(source=source)
                with zipfile.ZipFile(self.destination) as archive:
                    manifest = json.loads(archive.read('package-manifest.json'))
                    self.assertEqual(manifest['provenance']['runtime_source']['source_files'][staged],
                                     port.digest(self.runtime / staged))
                    self.assertNotIn('native/at1_qmap_atlas.hpp', manifest['provenance']['canonical_native_sources'])
                    self.assertEqual('upstream/runtime/' + staged in archive.namelist(), source)
                    if not source:
                        receipt = json.loads(archive.read('diagnostics/build/at1-resource-instrumentation.json'))
                        self.assertIn('0015CAB8', receipt['hooks'])
                if source:
                    bad = self.rewrite_archive({'upstream/runtime/' + staged: b'changed owner'})
                    error = 'complete runtime source binding mismatch'
                else:
                    # A self-consistent runtime identity without this owner may
                    # not attest a receipt containing the current Qmap hook.
                    def remove_owner(manifest):
                        del manifest['provenance']['runtime_source']['source_files'][staged]
                        rebind_archive_runtime(manifest)
                    bad = self.rewrite_archive({}, remove_owner)
                    error = 'native slice archive transform receipt mismatch: resource'
                with self.assertRaisesRegex(ValueError, error):
                    port.verify_archive(bad)
                self.destination.unlink()

    def test_archive_symlink_refused(self):
        with zipfile.ZipFile(self.destination, 'w') as archive:
            info = zipfile.ZipInfo('link')
            info.external_attr = (stat.S_IFLNK | 0o777) << 16
            archive.writestr(info, 'outside')
        with self.assertRaisesRegex(ValueError, 'unsafe/duplicate'):
            port.verify_archive(self.destination)

    def test_archive_tampered_member_hash_refused(self):
        self.call()
        replacement = self.root / 'tampered.zip'
        with zipfile.ZipFile(self.destination) as original, zipfile.ZipFile(replacement, 'w') as changed:
            for info in original.infolist():
                changed.writestr(info, b'tampered' if info.filename == 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf' else original.read(info))
        with self.assertRaisesRegex(ValueError, 'archive content hash mismatch'):
            port.verify_archive(replacement)

    def test_archive_missing_embedded_player_even_if_manifest_rewritten_refused(self):
        self.call()
        replacement = self.root / 'missing.zip'
        with zipfile.ZipFile(self.destination) as original, zipfile.ZipFile(replacement, 'w') as changed:
            for info in original.infolist():
                if info.filename == 'ArTonelico.exe':
                    continue
                data = original.read(info)
                if info.filename == 'package-manifest.json':
                    manifest = json.loads(data)
                    del manifest['files']['ArTonelico.exe']
                    data = json.dumps(manifest).encode()
                changed.writestr(info, data)
        with self.assertRaisesRegex(ValueError, 'embedded Windows startup archive inventory mismatch'):
            port.verify_archive(replacement)

    def test_personalized_ini_is_archive_only_and_paths_are_not_read_or_copied(self):
        textures = 'Z:\\не существует\\SLUS-21445\\replacements'
        original = (self.project / 'config/launcher-defaults.ini').read_bytes()
        result = self.call('--textures', textures)
        self.assertEqual((self.project / 'config/launcher-defaults.ini').read_bytes(), original)
        with zipfile.ZipFile(self.destination) as archive:
            data = archive.read('config/launcher-defaults.ini')
            self.assertNotIn(b'iso=', data)
            self.assertIn(('textures=' + textures + '\n').encode(), data)
            self.assertNotIn(b'renderer=', data)
            self.assertFalse(any(Path(n).suffix.lower() == '.iso' or 'SLUS-21445' in n for n in archive.namelist()))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['files']['config/launcher-defaults.ini']['sha256'], hashlib.sha256(data).hexdigest())
            self.assertEqual(result['provenance']['personalized_ini_keys'], ['textures'])

    def test_personalized_native_hd_does_not_select_external_gs(self):
        self.hd_sources()
        texture = put(self.root, 'private HD pack/SLUS-21445/replacements/do-not-copy.png', b'invented private HD pixels')
        textures = str(texture.parent)
        original = (self.project / 'config/launcher-defaults.ini').read_bytes()
        pack_before = {p.relative_to(texture.parent).as_posix(): p.read_bytes()
                       for p in texture.parent.rglob('*') if p.is_file()}
        result = self.call('--textures', textures)
        self.assertEqual((self.project / 'config/launcher-defaults.ini').read_bytes(), original)
        self.assertEqual(result['provenance']['native_hd'], self.hd_stamp())
        self.assertEqual(result['provenance']['producer_receipts']['runtime'], port.binding(self.nb / 'build-receipt.json'))
        with zipfile.ZipFile(self.destination) as archive:
            data = archive.read('config/launcher-defaults.ini')
            ini = configparser.ConfigParser(interpolation=None)
            ini.read_string(data.decode())
            self.assertNotIn('renderer', ini['launcher'])
            self.assertEqual(ini['launcher']['textures'], textures)
            self.assertNotIn(b'renderer=pcsx2', data)
            self.assertFalse(any('SLUS-21445' in n or n.endswith('.png') for n in archive.namelist()))
            self.assertFalse(any(n.startswith(('native/', 'src/', 'upstream/')) for n in archive.namelist()))
            self.assertIn(b'BSD 2-Clause License', archive.read(HD_NOTICE))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['files']['config/launcher-defaults.ini']['sha256'], hashlib.sha256(data).hexdigest())
        self.assertEqual({p.relative_to(texture.parent).as_posix(): p.read_bytes()
                          for p in texture.parent.rglob('*') if p.is_file()}, pack_before)
        self.assertEqual(result['provenance']['personalized_ini_keys'], ['textures'])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_source_retains_optional_native_irx_dependency(self):
        # CMake's AT1_NATIVE_CRI_CONTROL and exported qualification tools refer
        # to this project-level subtree, not a sibling checkout or runtime vendor.
        expected = {
            'third_party/bozo_native_irx/CMakeLists.txt': b'# qualification library\n',
            'third_party/bozo_native_irx/runtime/audio/mixer.cpp': b'// native mixer\n',
            'third_party/bozo_native_irx/include/bozo/native/compiled_irx.h': b'#pragma once\n',
            'third_party/bozo_native_irx/recompile.py': b'# native IRX compiler\n',
            'third_party/bozo_native_irx/LICENSE': b'invented MIT license\n',
        }
        for name, data in expected.items():
            put(self.project, name, data)
        excluded = ('third_party/bozo_native_irx/generated/unit_0000.cpp',
                    'third_party/bozo_native_irx/cache.irx',
                    'third_party/bozo_native_irx/module.elf')
        for name in excluded:
            put(self.project, name, b'not source distribution input')
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name, data in expected.items():
                self.assertEqual(archive.read(name), data)
            self.assertFalse(set(excluded) & set(archive.namelist()))
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_source_retains_vendored_license_and_notice_files(self):
        # The real pinned WGPU headers have LICENSE.MIT and LICENSE.BSD-3-Clause.
        # Their legal texts must survive SOURCE export with non-source suffixes.
        expected = {}
        for name in ('LICENSE', 'LICENSE.MIT', 'LICENSE.BSD-3-Clause', 'LICENCE', 'COPYING.vendor', 'NOTICE'):
            relative = 'tests/vendor/wgpu-native/' + name
            expected[relative] = ('unchanged invented license ' + name + '\n').encode()
            put(self.project, relative, expected[relative])
        excluded = ('tests/vendor/wgpu-native/LICENSE.elf',
                    'tests/vendor/wgpu-native/NOTICE.dds',
                    'tests/private/LICENSE.MIT', 'localization/NOTICE')
        for name in excluded:
            put(self.project, name, b'private or non-source fixture')
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name, contents in expected.items():
                self.assertEqual(archive.read(name), contents)
            self.assertFalse(set(excluded) & set(archive.namelist()))
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])


    def test_native_hd_source_export_includes_complete_mirrors_shader_and_xxhash_notice(self):
        self.hd_sources()
        self.assertEqual(port.HD_NATIVE_SOURCES, HD_SOURCES)
        self.assertEqual(port.HD_SAMPLING_SOURCE, HD_SAMPLING)
        result = self.call(source=True)
        self.assertEqual(result['kind'], 'source')
        canonical = result['provenance']['canonical_native_sources']
        bound = result['provenance']['runtime_source']['source_files']
        with zipfile.ZipFile(self.destination) as archive:
            for public, staged in HD_SOURCES.items():
                with self.subTest(public=public):
                    expected = (PROJECT / public).read_bytes()
                    self.assertEqual(archive.read(public), expected)
                    self.assertEqual(archive.read('upstream/runtime/' + staged), expected)
                    self.assertEqual(canonical[public], hashlib.sha256(expected).hexdigest())
                    self.assertEqual(bound[staged], canonical[public])
            fragment = archive.read(HD_SAMPLING)
            self.assertEqual(fragment, (PROJECT / HD_SAMPLING).read_bytes())
            self.assertEqual(canonical[HD_SAMPLING], hashlib.sha256(fragment).hexdigest())
            self.assertNotIn('native/at1_hd_sampling.wgsl', archive.namelist())
            self.assertIn(b'runtime/src/gs/gpu/at1_hd_textures.cpp', archive.read('upstream/runtime/CMakeLists.txt'))
            header = archive.read('upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h')
            notice = archive.read(HD_NOTICE)
            self.assertEqual(notice, header[:header.index(b'*/') + 2] + b'\n')
            for required in (b'Copyright (C)', b'Yann Collet', b'BSD 2-Clause License',
                             b'Redistribution and use', b'IN NO EVENT'):
                self.assertIn(required, notice)
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['files'][HD_NOTICE],
                             {'size': len(notice), 'sha256': hashlib.sha256(notice).hexdigest()})
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_native_hd_source_archive_requires_complete_inventory_even_if_manifest_rewritten(self):
        self.hd_sources()
        self.call(source=True)
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        members = (*HD_SOURCES, HD_SAMPLING,
                   *('upstream/runtime/' + staged for staged in HD_SOURCES.values()),
                   'upstream/runtime/' + HD_SHADER)
        for member in dict.fromkeys(members):
            with self.subTest(member=member):
                # Includes the former accepted omissions: canonical replacement
                # stream and staged textures.cpp, with honest ZIP membership.
                replacement = self.rewrite_archive({member: None})
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch') as caught:
                    port.verify_archive(replacement)
                self.assertIn(member, str(caught.exception))

    def test_native_hd_archive_requires_xxhash_notice_even_if_manifest_rewritten(self):
        self.hd_sources()
        for source in (True, False):
            with self.subTest(kind='source' if source else 'player'):
                self.call(source=source)
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                replacement = self.rewrite_archive({HD_NOTICE: None})
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch') as caught:
                    port.verify_archive(replacement)
                self.assertIn(HD_NOTICE, str(caught.exception))
                self.destination.unlink()

    def test_native_hd_player_archive_requires_exact_producer_provenance(self):
        self.hd_sources()
        self.call()
        self.assertEqual(port.verify_archive(self.destination)['provenance']['native_hd'], self.hd_stamp())
        mutations = (
            ('missing', lambda p: p.pop('native_hd')),
            ('incomplete inventory', lambda p: p['native_hd']['source_files'].pop('upstream/runtime/runtime/src/gs/gpu/pcsx2_replacement_key.hpp')),
            ('wrong backend', lambda p: p['native_hd'].update(backend='pcsx2')),
            ('wrong environment', lambda p: p['native_hd'].update(environment='PS2_TEXTURES')),
            ('stale hash', lambda p: p['native_hd']['source_files'].update({HD_SAMPLING: '0' * 64})),
        )
        for label, mutate in mutations:
            with self.subTest(provenance=label):
                replacement = self.rewrite_archive({}, lambda m: mutate(m['provenance']))
                with self.assertRaisesRegex(ValueError, 'archive native HD producer/source mismatch'):
                    port.verify_archive(replacement)

    def test_native_hd_source_archive_rejects_rehashed_modules_sampler_and_cmake(self):
        self.hd_sources()
        self.call(source=True)
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        fragment = (self.project / HD_SAMPLING).read_bytes()
        cases = (
            ('upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp', b'// rehashed changed canonical stream\n',
             'archive complete runtime source binding mismatch'),
            ('upstream/runtime/' + HD_SOURCES['upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp'], b'// rehashed changed staged textures\n',
             'archive complete runtime source binding mismatch'),
            (HD_SAMPLING, fragment + b'\n// rehashed changed canonical sampler\n',
             'archive complete runtime source binding mismatch'),
            ('upstream/runtime/' + HD_SHADER, b'// no embedded HD sampler\n',
             'archive complete runtime source binding mismatch'),
            ('upstream/runtime/' + HD_SHADER, fragment + b'\n' + fragment,
             'archive complete runtime source binding mismatch'),
            ('upstream/runtime/CMakeLists.txt', b'# HD module not consumed\n',
             'archive complete runtime source binding mismatch'),
        )
        for member, data, error in cases:
            with self.subTest(member=member, error=error):
                replacement = self.rewrite_archive({member: data})
                with self.assertRaisesRegex(ValueError, error):
                    port.verify_archive(replacement)

    def test_complete_profile_requires_hd_even_without_texture_pack(self):
        for staged in HD_SOURCES.values():
            (self.runtime / staged).unlink()
        self.rebind_runtime_receipt()
        for source, extra in ((False, ()), (False, ('--textures', 'Z:/not present/replacements')), (True, ())):
            with self.subTest(source=source, extra=extra):
                result = self.call(*extra, source=source, success=False)
                self.assertIn('missing regular input', result['error'])
                self.assertFalse(self.destination.exists())

    def test_native_hd_missing_or_tampered_modules_refused_with_honest_source_bindings(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        cases = (
            (self.project, 'upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp', None, 'missing regular input'),
            (self.project, 'upstream/runtime/runtime/src/gs/gpu/pcsx2_replacement_key.hpp', b'// changed key\n', 'canonical native/runtime source mismatch'),
            (self.runtime, HD_SOURCES['upstream/runtime/runtime/src/gs/gpu/at1_hd_gpu.inc'], None, 'missing regular input'),
            (self.runtime, HD_SOURCES['upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp'], b'// changed staged module\n', 'canonical native/runtime source mismatch'),
            (self.project, HD_SAMPLING, None, 'missing regular input'),
        )
        for root, name, replacement, error in cases:
            path = root / name
            original = path.read_bytes()
            with self.subTest(root=root.name, name=name):
                if replacement is None:
                    path.unlink()
                else:
                    path.write_bytes(original + replacement)
                # Admit the source snapshot honestly first: otherwise the generic
                # dirty-tree guard masks the optional-complete HD mirror check.
                self.rebind_runtime_receipt()
                self.refused(error, source=True)
                path.write_bytes(original)
                self.rebind_runtime_receipt()

    def test_native_hd_binding_omission_refused_and_committed_source_retained(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        staged = HD_SOURCES['upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp']
        cfg_path = self.project / 'config/runtime-text-binding.json'
        original = cfg_path.read_bytes()
        cfg = json.loads(original)
        del cfg['files'][staged]
        json_put(self.project, 'config/runtime-text-binding.json', cfg)
        self.refused('source file inventory drift', source=True)
        cfg_path.write_bytes(original)
        self.git(self.runtime, 'add', staged)
        self.git(self.runtime, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'tracked HD stream')
        self.rebind_runtime_receipt()
        result = self.call('--check', source=True)
        self.assertEqual(result['provenance']['runtime_source']['source_files'][staged], port.digest(self.runtime / staged))

    def test_native_hd_player_requires_exact_current_producer_stamp_even_without_personalization(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['provenance']['native_hd'], self.hd_stamp())
        stamp = self.hd_stamp()
        mutations = (
            ('missing', lambda r: r.pop('native_hd')),
            ('incomplete inventory', lambda r: r['native_hd']['source_files'].pop('upstream/runtime/runtime/src/gs/gpu/pcsx2_replacement_key.hpp')),
            ('wrong backend', lambda r: r['native_hd'].update(backend='pcsx2')),
            ('wrong environment', lambda r: r['native_hd'].update(environment='PS2_TEXTURES')),
        )
        for label, mutate in mutations:
            self.native_receipt['native_hd'] = json.loads(json.dumps(stamp))
            mutate(self.native_receipt)
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(stamp=label):
                self.refused('native HD producer receipt/source mismatch')
        # An honest new matching source pair + refreshed runtime identity does
        # not bless an old HD stamp. Refreshing that stamp is the passing control.
        self.native_receipt['native_hd'] = stamp
        public = 'upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp'
        data = (self.project / public).read_bytes() + b'\n// new reviewed HD source\n'
        put(self.project, public, data)
        put(self.runtime, HD_SOURCES[public], data)
        self.native_receipt['canonical_native_sources'][public] = port.digest(self.project / public)
        self.rebind_runtime_receipt()
        self.refused('native HD producer receipt/source mismatch')
        self.native_receipt['native_hd'] = self.hd_stamp()
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.assertEqual(self.call('--check')['provenance']['native_hd'], self.hd_stamp())

    def test_native_hd_embedded_shader_and_cmake_mismatches_refused_after_rebinding(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        fragment = (self.project / HD_SAMPLING).read_bytes()
        cases = (
            (HD_SHADER, b'// no embedded HD sampler\n', 'canonical native/runtime source mismatch'),
            (HD_SHADER, fragment + b'\n' + fragment, 'canonical native/runtime source mismatch'),
            ('CMakeLists.txt', b'# HD module not consumed\n', 'native source absent from runtime CMake consumer'),
        )
        for name, data, error in cases:
            path = self.runtime / name
            original = path.read_bytes()
            with self.subTest(consumer=name, error=error):
                path.write_bytes(data)
                self.rebind_runtime_receipt()
                self.refused(error, source=True)
                path.write_bytes(original)
                self.rebind_runtime_receipt()

    def test_native_hd_missing_xxhash_notice_refused_even_with_matching_mirrors_and_stamp(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        public = 'upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h'
        data = b'/* xxHash copyright, but missing the BSD license */\n'
        put(self.project, public, data)
        put(self.runtime, HD_SOURCES[public], data)
        self.native_receipt['native_hd'] = self.hd_stamp()
        self.rebind_runtime_receipt()
        self.refused('missing xxHash BSD notice', source=True)

    def test_personalized_ini_rejects_newline_injection(self):
        self.hd_sources()
        for value in ['textures\nprofile=steam-deck', 'textures\rprofile=oops', 'x\u2028key=value', ' textures', 'textures ', '']:
            with self.subTest(value=value):
                result = self.call('--textures', value, success=False)
                self.assertIn('unsafe --textures', result['error'])
                self.assertFalse(self.destination.exists())

    def test_source_never_personalized(self):
        result = self.call('--textures', 'own-textures', source=True, success=False)
        self.assertIn('PLAYER-only', result['error'])
        self.assertFalse(self.destination.exists())
        with self.assertRaises(SystemExit):
            port.parser().parse_args(['--source-only', '--renderer', 'native'])

    def test_ru_player_explicit_pair_exact_paths_hashes_and_japanese_defaults(self):
        original = (self.project / 'config/launcher-defaults.ini').read_bytes()
        result = self.call(*self.ru_flags())
        self.assertEqual(result['status'], 'exported')
        expected = {'localization/ru-opening/opening.at1ru': self.ru_inputs[0],
                    'localization/ru-opening/basic-ui.at1ui': self.ru_inputs[1]}
        with zipfile.ZipFile(self.destination) as archive:
            self.assertEqual({n for n in archive.namelist() if n.endswith(('.at1ru', '.at1ui'))}, set(expected))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['provenance']['ru_player_packages'], {n: port.binding(p) for n, p in expected.items()})
            for name, path in expected.items():
                self.assertEqual(archive.read(name), path.read_bytes())
                self.assertEqual(manifest['files'][name], port.binding(path))
            ini = configparser.ConfigParser(interpolation=None)
            ini.read_string(archive.read('config/launcher-defaults.ini').decode())
            self.assertEqual(ini['launcher']['language'], 'japanese')
            self.assertEqual(ini['launcher']['text_package'], '')
            self.assertEqual(ini['launcher']['ui_text_package'], '')
            self.assertIn(b'embedded original source bytes', archive.read('NOTICES.md'))
            self.assertNotIn('Launch-Russian.cmd', archive.namelist())
        self.assertEqual((self.project / 'config/launcher-defaults.ini').read_bytes(), original)
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_ru_pair_required_and_source_never_accepts_private_payload_inputs(self):
        flags = self.ru_flags()
        for extra in (flags[:2], flags[2:]):
            with self.subTest(extra=extra):
                result = self.call(*extra, success=False)
                self.assertIn('must be supplied together', result['error'])
                self.assertFalse(self.destination.exists())
        for extra in (flags[:2], flags[2:], flags):
            with self.subTest(source_extra=extra):
                result = self.call(*extra, source=True, success=False)
                self.assertIn('PLAYER-only', result['error'])
                self.assertFalse(self.destination.exists())

    def test_ru_check_is_read_only(self):
        before = {p.relative_to(self.root).as_posix(): port.binding(p) for p in self.root.rglob('*') if p.is_file()}
        result = self.call(*self.ru_flags(), '--check')
        self.assertEqual(result['status'], 'checked-only')
        self.assertEqual(set(result['provenance']['ru_player_packages']),
                         {'localization/ru-opening/opening.at1ru', 'localization/ru-opening/basic-ui.at1ui'})
        self.assertFalse(result['archive_created'])
        self.assertEqual({p.relative_to(self.root).as_posix(): port.binding(p) for p in self.root.rglob('*') if p.is_file()}, before)

    def test_ru_bad_magic_versions_and_short_input_refused(self):
        for path, bad_headers in zip(self.ru_inputs, ((b'AT1RU01\0', b'AT1RU02\0', b'AT1RU03x'),
                                                     (b'AT1UI02\0', b'AT1RU03\0', b'AT1UI01x'))):
            original = path.read_bytes()
            for bad in bad_headers:
                with self.subTest(path=path.name, magic=bad):
                    path.write_bytes(bad + b'invented body')
                    result = self.call(*self.ru_flags(), success=False)
                    self.assertIn('magic mismatch', result['error'])
                    self.assertFalse(self.destination.exists())
            for short in (b'', original[:7]):
                with self.subTest(path=path.name, length=len(short)):
                    path.write_bytes(short)
                    result = self.call(*self.ru_flags(), success=False)
                    self.assertIn('size bound', result['error'])
            path.write_bytes(original)

    def test_ru_reader_size_bounds_and_nonregular_inputs_refused(self):
        for path, (_, _, magic, limit) in zip(self.ru_inputs, port.RU_PACKAGES):
            original = path.read_bytes()
            with self.subTest(path=path.name):
                # Sparse fixture: prove the inclusive bound without copying MiB.
                with path.open('r+b') as stream:
                    stream.truncate(limit)
                self.assertEqual(port.ru_package(path, magic, limit), path)
                with path.open('r+b') as stream:
                    stream.truncate(limit + 1)
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('size bound', result['error'])
                path.unlink()
                path.mkdir()
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('regular RU package input required', result['error'])
                path.rmdir()
                os.mkfifo(path)
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('regular RU package input required', result['error'])
                path.unlink()
                path.write_bytes(original)
        self.assertFalse(self.destination.exists())

    def test_ru_missing_and_symlink_inputs_refused(self):
        for path in self.ru_inputs:
            original = path.read_bytes()
            with self.subTest(path=path.name):
                path.unlink()
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('No such file', result['error'])
                target = put(self.root, 'real ' + path.name, original)
                path.symlink_to(target)
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('symlink RU package input refused', result['error'])
                path.unlink()
                path.write_bytes(original)
        linked = self.root / 'linked RU inputs'
        linked.symlink_to(self.ru_inputs[0].parent, target_is_directory=True)
        flags = self.ru_flags()
        flags[1] = str(linked / self.ru_inputs[0].name)
        result = self.call(*flags, success=False)
        self.assertIn('symlink RU package input refused', result['error'])
        self.assertFalse(self.destination.exists())

    def test_ru_defaults_may_not_auto_enable_translation(self):
        path = self.project / 'config/launcher-defaults.ini'
        original = path.read_text()
        for key, value in (('language', 'ru-opening'), ('text_package', 'localization/ru-opening/opening.at1ru'),
                           ('ui_text_package', 'localization/ru-opening/basic-ui.at1ui')):
            with self.subTest(key=key):
                path.write_text(original.replace('\n' + key + '=' + ('japanese' if key == 'language' else '') + '\n',
                                                 '\n' + key + '=' + value + '\n'))
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('must keep japanese', result['error'])
        path.write_text(original)

    def test_ru_canonical_module_drift_and_missing_public_source_refused(self):
        for name in port.RU_NATIVE_FILES:
            path = self.project / 'native' / name
            original = path.read_bytes()
            with self.subTest(name=name):
                path.write_bytes(original + b'changed canonical')
                direct = port.runtime_native_path(name) == 'native/' + name
                if direct:
                    self.refused('complete native producer/source inventory mismatch')
                else:
                    self.refused('canonical native/runtime source mismatch', source=True)
                path.unlink()
                self.refused('canonical native/runtime source missing' if direct else 'missing regular input', source=True)
                path.write_bytes(original)

    def test_ru_missing_staged_module_even_after_source_rebinding_refused(self):
        for name in port.RU_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if public == staged:
                path = self.runtime / 'CMakeLists.txt'
                original = path.read_bytes()
                marker = port._NATIVE_SOURCES.direct_cmake_source(public).encode()
                self.assertIn(marker, original)
                with self.subTest(name=name):
                    path.write_bytes(original.replace(marker, b''))
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    self.refused('native source absent from runtime CMake consumer', source=True)
                    path.write_bytes(original)
            else:
                path = self.runtime / staged
                original = path.read_bytes()
                with self.subTest(name=name):
                    path.unlink()
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    self.refused('missing regular input', source=True)
                    path.write_bytes(original)
        self.bind_source(self.runtime, 'runtime-text-binding')

    def test_ru_source_binding_omission_and_staged_tamper_refused(self):
        cfg_path = self.project / 'config/runtime-text-binding.json'
        original_cfg = cfg_path.read_bytes()
        for name in port.RU_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged == 'native/' + name:
                with self.subTest(name=name):
                    retired = put(self.runtime, port._NATIVE_SOURCES.native_mirrors(name)['native/' + name], 'retired source')
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    self.refused('retired native runtime mirror in source binding', source=True)
                    retired.unlink()
                    cfg_path.write_bytes(original_cfg)
                continue
            path = self.runtime / staged
            original = path.read_bytes()
            with self.subTest(name=name):
                cfg = json.loads(original_cfg)
                del cfg['files'][staged]
                json_put(self.project, 'config/runtime-text-binding.json', cfg)
                self.refused('source file inventory drift', source=True)
                cfg_path.write_bytes(original_cfg)
                path.write_bytes(original + b'tampered staged source')
                self.refused('source content drift', source=True)
                path.write_bytes(original)

    def test_partial_runtime_without_ui_modules_is_refused_for_both_package_kinds(self):
        for name in port.RU_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        self.rebind_runtime_receipt()
        for source in (False, True):
            with self.subTest(source=source):
                self.refused('missing regular input', source=source)

    def test_ru_archive_missing_pair_member_even_if_manifest_rewritten_refused(self):
        self.call(*self.ru_flags())
        for _, name, *_ in port.RU_PACKAGES:
            with self.subTest(name=name):
                replacement = self.rewrite_archive({name: None})
                with self.assertRaisesRegex(ValueError, 'paired RU PLAYER packages missing'):
                    port.verify_archive(replacement)

    def test_source_archive_rejects_ru_and_generated_game_members_even_if_hashed(self):
        self.call(source=True)
        for name in ('localization/ru-opening/opening.at1ru', 'localization/ru-opening/basic-ui.at1ui',
                     'localization/retail-catalog.json', 'localization/ru-opening/basic-ui-ru.source-bound.json',
                     'native/unit_00AF.cpp', 'upstream/runtime/table.cpp', 'original.elf', 'RPK.BIN'):
            with self.subTest(name=name):
                replacement = self.rewrite_archive({name: b'must-not-ship'})
                with self.assertRaisesRegex(ValueError, 'archive complete runtime source inventory mismatch' if name.startswith('upstream/runtime/') else 'non-source archive member'):
                    port.verify_archive(replacement)

    def test_source_archive_requires_full_ru_module_inventory_and_binding(self):
        self.call(source=True)
        for name in port.RU_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            members = (public,) if public == staged else (public, 'upstream/runtime/' + staged)
            for member in members:
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'tampered but rehashed'})
                    with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                        port.verify_archive(replacement)

    def test_source_export_refuses_ru_or_generated_members_in_upstream_roster(self):
        for name in ('runtime/opening.at1ru', 'runtime/basic-ui.at1ui', 'runtime/unit_000A.cpp', 'runtime/table.cpp'):
            with self.subTest(name=name):
                path = put(self.runtime, name, 'must-not-ship')
                self.bind_source(self.runtime, 'runtime-text-binding')
                self.refused('non-source upstream member', source=True)
                path.unlink()
        self.bind_source(self.runtime, 'runtime-text-binding')

    def name_sources(self, hooks=False):
        """The shared fixture already stages the complete current profile."""
        self.assertTrue(self.complete_native_profile)

    def system_sources(self, hooks=False):
        """The shared fixture already stages the complete current profile."""
        self.assertTrue(self.complete_native_profile)

    def test_system_modules_are_required_without_bundling_russian_payload(self):
        self.assertEqual(port.SYSTEM_UI_FILES, ('at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp',
                         'at1_text_renderer.hpp', 'at1_ui_coordinates.hpp', 'at1_window_ui.hpp', 'at1_pc_settings_model.hpp'))
        self.assertEqual(port.runtime_native_path('at1_native_ui_bridge.hpp'), 'runtime/src/gs/gpu/at1_native_ui_bridge.hpp')
        for source in (False, True):
            with self.subTest(source=source):
                result = self.call(source=source)
                self.assertTrue({'native/' + n for n in port.SYSTEM_NATIVE_FILES} <= set(result['provenance']['canonical_native_sources']))
                self.assertEqual('system_menu_hooks' in result['provenance'], not source)
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                self.destination.unlink()

    def test_system_runtime_cannot_omit_shared_ui_modules(self):
        for name in port.RU_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        self.rebind_runtime_receipt()
        for source in (False, True):
            with self.subTest(source=source):
                self.refused('missing regular input', source=source)

    def test_system_source_and_player_export_bind_the_pair_and_ui_ownership(self):
        self.system_sources(hooks=True)
        source = self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name in port.SYSTEM_NATIVE_FILES:
                public, staged = 'native/' + name, port.runtime_native_path(name)
                self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                 port.digest(self.project / public))
                if public == staged:
                    self.assertNotIn('upstream/runtime/runtime/src/' + name, archive.namelist())
                else:
                    self.assertEqual(archive.read(public), archive.read('upstream/runtime/' + staged))
                    self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                     source['provenance']['runtime_source']['source_files'][staged])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        self.destination.unlink()
        player = self.call()
        expected = {port.runtime_native_path(n): player['provenance']['canonical_native_sources']['native/' + n]
                    for n in port.SYSTEM_UI_FILES}
        self.assertEqual(player['provenance']['system_menu_hooks'], {'staged_module_sources': expected})
        with zipfile.ZipFile(self.destination) as archive:
            record = json.loads(archive.read('diagnostics/build/at1-ui-instrumentation.json'))
        self.assertEqual(set(record['module_sources']), {'native/' + n for n in (
            'at1_ui_text.cpp', 'at1_ui_text.hpp', 'at1_input_prompts.cpp', 'at1_input_prompts.hpp', 'at1_text_layout.hpp',
            'at1_help_layout.hpp',
            *port.SYSTEM_UI_FILES)})
        bridge = 'native/at1_native_ui_bridge.hpp'
        self.assertIn(bridge, player['provenance']['canonical_native_sources'])
        self.assertNotIn(bridge, record['module_sources'])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_system_missing_or_changed_public_and_staged_modules_refuse_export(self):
        self.system_sources(hooks=True)
        for name in port.SYSTEM_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if public == staged:
                path = self.project / public
                original = path.read_bytes()
                path.write_bytes(original + b'changed')
                self.refused('complete native producer/source inventory mismatch')
                path.unlink()
                self.refused('canonical native/runtime source missing', source=True)
                path.write_bytes(original)
                continue
            for root, relative in ((self.project, public), (self.runtime, staged)):
                path = root / relative
                original = path.read_bytes()
                for source in (False, True):
                    with self.subTest(name=name, root=root.name, source=source):
                        try:
                            path.unlink()
                            self.refused('missing regular input' if root == self.project else 'source file inventory drift', source=source)
                            path.write_bytes(original + b'changed')
                            self.refused('canonical native/runtime source mismatch' if root == self.project
                                         else 'source content drift', source=source)
                        finally:
                            path.write_bytes(original)

    def test_system_partial_staging_still_requires_pair_after_rebinding(self):
        self.system_sources()
        for name in port.SYSTEM_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if public == staged:
                path = self.runtime / 'CMakeLists.txt'
                original = path.read_bytes()
                path.write_bytes(original.replace(port._NATIVE_SOURCES.direct_cmake_source(public).encode(), b''))
                error = 'native source absent from runtime CMake consumer'
            else:
                path = self.runtime / staged
                original = path.read_bytes()
                path.unlink()
                error = 'missing regular input'
            self.rebind_runtime_receipt()
            for source in (False, True):
                with self.subTest(name=name, source=source):
                    self.refused(error, source=source)
            path.write_bytes(original)
        self.rebind_runtime_receipt()

    def test_system_runtime_cmake_consumer_is_required_even_after_rebinding(self):
        self.system_sources()
        put(self.runtime, 'CMakeLists.txt', '# staged pair is not compiled\n')
        self.rebind_runtime_receipt()
        for source in (False, True):
            with self.subTest(source=source):
                self.refused('native source absent from runtime CMake consumer', source=source)

    def test_system_cmake_reference_requires_whole_absent_pair_after_rebinding(self):
        self.system_sources()
        for name in port.SYSTEM_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        self.rebind_runtime_receipt()
        for remove_public in (False, True):
            if remove_public:
                for name in port.SYSTEM_NATIVE_FILES:
                    (self.project / 'native' / name).unlink()
            for source in (False, True):
                with self.subTest(remove_public=remove_public, source=source):
                    self.refused('missing regular input', source=source)

    def test_system_ui_receipt_requires_modules_even_when_staged_claims_are_removed(self):
        self.system_sources(hooks=True)
        for name in port.SYSTEM_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        for name in port.SYSTEM_UI_FILES:
            self.native_receipt['ui_text_hooks']['staged_module_sources'].pop(port.runtime_native_path(name))
        put(self.runtime, 'CMakeLists.txt', '# System staging and CMake reference both removed\n')
        self.rebind_runtime_receipt()
        self.refused('missing regular input')

    def test_system_ui_producer_requires_matching_module_hashes_and_ownership(self):
        self.system_sources(hooks=True)
        generated = Path(self.native_receipt['generated'])
        receipt_path = generated / 'at1-ui-instrumentation.json'
        record = json.loads(receipt_path.read_text())
        original = json.loads(json.dumps(self.native_receipt))
        mutations = [
            (lambda r, n: r.pop('system_widgets'), 'System UI producer module inventory mismatch'),
            (lambda r, n: n['ui_text_hooks'].pop('staged_module_sources'), 'System UI producer module inventory mismatch'),
            (lambda r, n: n['ui_text_hooks'].update(staged_module_sources=None), 'System UI producer module inventory mismatch'),
        ]
        for name in port.SYSTEM_UI_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            mutations.extend([
                (lambda r, n, p=public: r['module_sources'].pop(p), 'System UI producer module inventory mismatch'),
                (lambda r, n, s=staged: n['ui_text_hooks']['staged_module_sources'].update({s: '0' * 64}),
                 'System UI producer module inventory mismatch'),
            ])
        for name in port.SYSTEM_NATIVE_FILES:
            mutations.append((lambda r, n, p='native/' + name: n['canonical_native_sources'].pop(p),
                              'complete native producer/source inventory mismatch'))
        for mutate, error in mutations:
            changed = json.loads(json.dumps(record))
            self.native_receipt = json.loads(json.dumps(original))
            mutate(changed, self.native_receipt)
            json_put(generated, receipt_path.name, changed)
            self.native_receipt['ui_text_hooks']['receipt'].update(port.binding(receipt_path))
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(error=error, producer=self.native_receipt['ui_text_hooks']):
                self.refused(error)

    def test_system_source_archive_rejects_missing_or_rehashed_mirrors_and_bindings(self):
        self.system_sources()
        self.call(source=True)
        for name in port.SYSTEM_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            for member in ((public,) if public == staged else (public, 'upstream/runtime/' + staged)):
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'changed but rehashed'})
                    with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                        port.verify_archive(replacement)
            mutations = [lambda m, p=public: m['provenance']['canonical_native_sources'].pop(p)]
            if public != staged:
                mutations.append(lambda m, s=staged: m['provenance']['runtime_source']['source_files'].pop(s))
            for mutate in mutations:
                replacement = self.rewrite_archive({}, mutate)
                with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                    port.verify_archive(replacement)
        cmake = b'# complete sources do not compile the System consumer\n'
        def rebind_cmake(manifest):
            manifest['provenance']['runtime_source']['source_files']['CMakeLists.txt'] = hashlib.sha256(cmake).hexdigest()
            rebind_archive_runtime(manifest)
        replacement = self.rewrite_archive({'upstream/runtime/CMakeLists.txt': cmake}, rebind_cmake)
        with self.assertRaisesRegex(ValueError, 'archive native CMake consumer missing'):
            port.verify_archive(replacement)

    def test_system_source_archive_cmake_requires_pair_after_all_module_evidence_is_removed(self):
        self.system_sources()
        self.call(source=True)
        removed = {}
        for name in port.SYSTEM_NATIVE_FILES:
            removed['native/' + name] = None
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                removed['upstream/runtime/' + staged] = None
        def erase_module_evidence(manifest):
            for name in port.SYSTEM_NATIVE_FILES:
                manifest['provenance']['canonical_native_sources'].pop('native/' + name)
                staged = port.runtime_native_path(name)
                if staged != 'native/' + name:
                    manifest['provenance']['runtime_source']['source_files'].pop(staged)
            rebind_archive_runtime(manifest)
        replacement = self.rewrite_archive(removed, erase_module_evidence)
        with self.assertRaisesRegex(ValueError, 'archive complete native source inventory mismatch'):
            port.verify_archive(replacement)

    def test_system_player_archive_requires_bound_ui_ownership(self):
        self.system_sources(hooks=True)
        self.call()
        for name in port.SYSTEM_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            mutations = [
                (lambda m, p='native/' + name: m['provenance']['canonical_native_sources'].pop(p),
                 'archive complete native source inventory mismatch')]
            if staged != 'native/' + name:
                mutations.append((lambda m, s=staged: m['provenance']['runtime_source']['source_files'].pop(s),
                                  'complete source-tree/modified-file disagreement'))
            if name in port.SYSTEM_UI_FILES:
                mutations.append(
                    (lambda m, s=staged: m['provenance']['system_menu_hooks']['staged_module_sources'].pop(s),
                     'System UI producer module inventory mismatch'))
            for mutate, error in mutations:
                with self.subTest(name=name, error=error):
                    replacement = self.rewrite_archive({}, mutate)
                    with self.assertRaisesRegex(ValueError, error):
                        port.verify_archive(replacement)
        replacement = self.rewrite_archive({}, lambda m: m['provenance'].pop('system_menu_hooks'))
        with self.assertRaisesRegex(ValueError, 'System UI producer module inventory mismatch'):
            port.verify_archive(replacement)
        member = 'diagnostics/build/at1-ui-instrumentation.json'
        with zipfile.ZipFile(self.destination) as archive:
            record = json.loads(archive.read(member))
        record.pop('system_widgets')
        replacement = self.rewrite_archive({member: json.dumps(record).encode()},
            lambda m: m['provenance']['native_pipeline']['ui_text'].update(receipt=m['files'][member]))
        with self.assertRaisesRegex(ValueError, 'System UI producer module inventory mismatch'):
            port.verify_archive(replacement)

    def test_name_source_and_player_exports_bind_the_current_modules_and_hooks(self):
        self.name_sources(hooks=True)
        source = self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            names = set(archive.namelist())
            self.assertTrue(set(port.NAME_SOURCE_TOOLS) <= names)
            for name in port.NAME_NATIVE_FILES:
                public, staged = 'native/' + name, port.runtime_native_path(name)
                self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                 port.digest(self.project / public))
                if public == staged:
                    self.assertNotIn('upstream/runtime/runtime/src/' + name, names)
                else:
                    self.assertEqual(archive.read(public), archive.read('upstream/runtime/' + staged))
                    self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                     source['provenance']['runtime_source']['source_files'][staged])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        self.destination.unlink()
        player = self.call()
        hooks = player['provenance']['name_text_hooks']
        self.assertEqual(hooks['script'], port.binding(self.project / 'tools/instrument_name_text_units.py'))
        self.assertEqual(hooks['staged_module_sources'], self.native_receipt['name_text_hooks']['staged_module_sources'])
        self.assertTrue(all(isinstance(value, str) for value in hooks['staged_module_sources'].values()))
        with zipfile.ZipFile(self.destination) as archive:
            self.assertFalse(any(n.startswith(('native/', 'upstream/')) for n in archive.namelist()))
            self.assertNotIn('/historical/', archive.read('package-manifest.json').decode())
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_name_missing_and_tampered_public_or_staged_sources_refuse_both_exports(self):
        self.name_sources(hooks=True)
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        for name in port.NAME_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if public == staged:
                path = self.project / public
                original = path.read_bytes()
                path.write_bytes(original + b'tampered')
                self.refused('complete native producer/source inventory mismatch')
                path.unlink()
                self.refused('canonical native/runtime source missing', source=True)
                path.write_bytes(original)
                continue
            for root, relative in ((self.project, public), (self.runtime, staged)):
                path = root / relative
                original = path.read_bytes()
                for source in (False, True):
                    with self.subTest(name=name, root=root.name, source=source):
                        try:
                            path.unlink()
                            self.refused('missing regular input' if root == self.project else 'source file inventory drift', source=source)
                            path.write_bytes(original + b'tampered')
                            self.refused('canonical native/runtime source mismatch' if root == self.project
                                         else 'source content drift', source=source)
                        finally:
                            path.write_bytes(original)

    def test_name_one_sided_sources_refuse_even_with_fresh_source_binding(self):
        self.name_sources()
        for root, names in ((self.project, ['native/' + n for n in port.NAME_NATIVE_FILES]),
                            (self.runtime, [port.runtime_native_path(n) for n in port.NAME_NATIVE_FILES
                                            if port.runtime_native_path(n) != 'native/' + n])):
            originals = {n: (root / n).read_bytes() for n in names}
            for missing in ([n] for n in names):
                with self.subTest(root=root.name, missing=missing):
                    for n in missing:
                        (root / n).unlink()
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    error = 'canonical native/runtime source missing' if missing == ['native/at1_name_text.cpp'] else 'missing regular input'
                    self.refused(error, source=True)
                    for n in missing:
                        put(root, n, originals[n])
            # Removing the whole side must not turn the optional feature off.
            for n in names:
                (root / n).unlink()
            self.bind_source(self.runtime, 'runtime-text-binding')
            self.refused('missing regular input', source=True)
            for n in names:
                put(root, n, originals[n])
        self.bind_source(self.runtime, 'runtime-text-binding')

    def test_name_binding_omission_refused_and_committed_source_retained(self):
        self.name_sources()
        cfg_path = self.project / 'config/runtime-text-binding.json'
        original_cfg = cfg_path.read_bytes()
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged == 'native/' + name:
                retired = put(self.runtime, 'runtime/src/' + name, 'retired name source')
                self.bind_source(self.runtime, 'runtime-text-binding')
                self.refused('retired native runtime mirror in source binding', source=True)
                retired.unlink()
                cfg_path.write_bytes(original_cfg)
                continue
            cfg = json.loads(original_cfg)
            del cfg['files'][staged]
            json_put(self.project, 'config/runtime-text-binding.json', cfg)
            with self.subTest(staged=staged):
                self.refused('source file inventory drift', source=True)
            cfg_path.write_bytes(original_cfg)
        # The complete current snapshot binds committed and modified files alike.
        self.git(self.runtime, 'add', *(port.runtime_native_path(n) for n in port.NAME_NATIVE_FILES
                                         if port.runtime_native_path(n) != 'native/' + n))
        self.git(self.runtime, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'tracked names')
        self.bind_source(self.runtime, 'runtime-text-binding')
        result = self.call('--check', source=True)
        for name in port.NAME_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if staged == public:
                self.assertEqual(result['provenance']['canonical_native_sources'][public],
                                 port.digest(self.project / public))
            else:
                self.assertEqual(result['provenance']['runtime_source']['source_files'][staged],
                                 port.digest(self.runtime / staged))

    def test_every_native_producer_is_required_for_player_export(self):
        original = json.loads(json.dumps(self.native_receipt))
        for mode, _ in port.build_helper().NATIVE_TRANSFORMS:
            self.native_receipt = json.loads(json.dumps(original))
            self.native_receipt.pop(mode + '_hooks')
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(producer=mode):
                self.refused('native PC profile requires producer: ' + mode)
        self.native_receipt = original
        json_put(self.nb, 'build-receipt.json', original)
        result = self.call('--check')
        self.assertEqual(set(result['provenance']['native_pipeline']),
                         {mode for mode, _ in port.build_helper().NATIVE_TRANSFORMS})

    def test_name_hooks_bind_exact_script_and_sha_string_module_inventory(self):
        self.name_sources(hooks=True)
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        original = json.loads(json.dumps(self.native_receipt['name_text_hooks']))
        script = self.project / 'tools/instrument_name_text_units.py'
        data = script.read_bytes()
        script.write_bytes(data + b'changed instrumenter')
        self.refused('tools/instrument_name_text_units.py content/receipt drift')
        script.unlink()
        self.refused('texture-label source missing/symlink')
        script.write_bytes(data)
        mutations = [(lambda h: h['script'].update(path='/history/instrument_ui_text_units.py'), 'build source path mismatch'),
                     (lambda h: h.pop('script'), 'missing build source binding'),
                     (lambda h: h.pop('staged_module_sources'), 'staged_module_sources inventory mismatch'),
                     (lambda h: h['staged_module_sources'].update({'runtime/src/unrelated.cpp': 'a' * 64}), 'staged_module_sources inventory mismatch')]
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            mutations.extend([
                (lambda h, s=staged: h['staged_module_sources'].pop(s), 'staged_module_sources inventory mismatch'),
                (lambda h, s=staged: h['staged_module_sources'].update({s: '0' * 64}), 'canonical/runtime source binding mismatch'),
                (lambda h, s=staged: h['staged_module_sources'].update({s: port.binding(
                    (self.project if s.startswith('native/') else self.runtime) / s)}), 'canonical/runtime source binding mismatch')])
        for mutate, error in mutations:
            hooks = json.loads(json.dumps(original))
            mutate(hooks)
            self.native_receipt['name_text_hooks'] = hooks
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(hooks=hooks):
                self.refused(error)

    def test_name_enabled_producer_requires_text_ui_metadata_and_actual_module_pair(self):
        self.name_sources(hooks=True)
        for key in ('text_hooks', 'ui_text_hooks'):
            record = self.native_receipt.pop(key)
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(key=key):
                self.refused('native PC profile requires producer')
            self.native_receipt[key] = record
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        for name in port.NAME_NATIVE_FILES:
            (self.project / 'native' / name).unlink()
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        self.native_receipt['runtime_source'] = self.bind_source(self.runtime, 'runtime-text-binding')
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.refused('missing regular input')

    def test_name_source_export_and_verify_require_instrumenter_dependency_closure(self):
        self.name_sources()
        self.call(source=True)
        for name in port.NAME_SOURCE_TOOLS:
            with self.subTest(archive_missing=name):
                replacement = self.rewrite_archive({name: None})
                expected = ('campaign SOURCE requires' if name in port.CAMPAIGN_SOURCE_FILES else
                            'required archive inventory missing|archive complete runtime source inventory mismatch')
                with self.assertRaisesRegex(ValueError, expected):
                    port.verify_archive(replacement)
        self.destination.unlink()
        for name in port.NAME_SOURCE_TOOLS:
            path = self.project / name
            original = path.read_bytes()
            path.unlink()
            with self.subTest(export_missing=name):
                self.refused('texture-label source missing/symlink', source=True)
            path.write_bytes(original)

    def test_name_source_archive_relocated_real_instrumenter_import_closure(self):
        self.name_sources()
        # Current names snapshot lazily authenticates the native UI list; stage
        # the real transitive UI/profile inputs, not only the old CLI imports.
        closure = port.name_source_tools(lambda name: (PROJECT/name).read_bytes())
        modules = tuple(name for name in closure if name.endswith('.py'))
        for name in closure:
            put(self.project, name, (PROJECT / name).read_bytes())
        for name in port.NAME_NATIVE_FILES:
            data = (PROJECT / 'native' / name).read_bytes()
            put(self.project, 'native/' + name, data)
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                put(self.runtime, staged, data)
        self.bind_source(self.runtime, 'runtime-text-binding')
        self.call(source=True)
        port.verify_archive(self.destination)
        relocated = self.root / 'relocated SOURCE with spaces'
        with zipfile.ZipFile(self.destination) as archive:
            archive.extractall(relocated)
        # Isolated Python and absolute module origins prevent silently borrowing
        # missing imports from the live project's tools or an inherited PYTHONPATH.
        check = """import importlib, pathlib, sys
root = pathlib.Path(sys.argv[1]).resolve()
sys.path.insert(0, str(root / 'tools'))
for relative in sys.argv[2:]:
    module = importlib.import_module(pathlib.Path(relative).stem)
    assert pathlib.Path(module.__file__).resolve() == root / relative, module.__file__
module = importlib.import_module('instrument_name_text_units')
ui = importlib.import_module('instrument_ui_text_units')
assert ui.active_profile().profile_sha256
sys.argv = [str(root / 'tools/instrument_name_text_units.py'), '--help']
module.main()
"""
        result = subprocess.run([sys.executable, '-I', '-B', '-c', check, str(relocated), *modules],
                                cwd=relocated, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('{snapshot,apply}', result.stdout)

    def test_name_source_archive_missing_or_rehashed_tampered_mirrors_refused(self):
        self.name_sources()
        self.call(source=True)
        for name in port.NAME_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            for member in ((public,) if public == staged else (public, 'upstream/runtime/' + staged)):
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'tampered but rehashed'})
                    with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                        port.verify_archive(replacement)
        for side in ('native/', 'upstream/runtime/'):
            members = {side + (n if side == 'native/' else port.runtime_native_path(n)): None
                       for n in port.NAME_NATIVE_FILES
                       if side == 'native/' or port.runtime_native_path(n) != 'native/' + n}
            with self.subTest(missing_side=side):
                replacement = self.rewrite_archive(members)
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch'):
                    port.verify_archive(replacement)
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            public = 'native/' + name
            mutations = [lambda m, p=public: m['provenance']['canonical_native_sources'].pop(p)]
            if public != staged:
                mutations.append(lambda m, s=staged: m['provenance']['runtime_source']['source_files'].pop(s))
            for mutate in mutations:
                replacement = self.rewrite_archive({}, mutate)
                with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                    port.verify_archive(replacement)
            changes = {public: b'canonical source tampered'}
            if public != staged:
                changes['upstream/runtime/' + staged] = b'both mirrors tampered'
            replacement = self.rewrite_archive(changes)
            with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                port.verify_archive(replacement)

    def test_name_player_archive_verifies_normalized_hook_evidence(self):
        self.name_sources(hooks=True)
        self.call()
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            mutations = [
                (lambda m, s=staged: m['provenance']['name_text_hooks']['staged_module_sources'].pop(s), 'staged_module_sources inventory mismatch'),
                (lambda m, s=staged: m['provenance']['name_text_hooks']['staged_module_sources'].update({s: '0' * 64}), 'canonical/runtime source binding mismatch'),
                (lambda m, p='native/' + name: m['provenance']['canonical_native_sources'].pop(p), 'archive complete native source inventory mismatch')]
            if staged != 'native/' + name:
                mutations.append((lambda m, s=staged: m['provenance']['runtime_source']['source_files'].pop(s),
                                  'complete source-tree/modified-file disagreement'))
            for mutate, error in mutations:
                with self.subTest(name=name, error=error):
                    replacement = self.rewrite_archive({}, mutate)
                    with self.assertRaisesRegex(ValueError, error):
                        port.verify_archive(replacement)
        replacement = self.rewrite_archive({}, lambda m: m['provenance']['name_text_hooks']['script'].update(sha256='invalid'))
        with self.assertRaisesRegex(ValueError, 'archive native producer provenance mismatch: name_text'):
            port.verify_archive(replacement)

    def direct_source_args(self):
        return port.parser().parse_args(['--source-only', '--project', str(self.project),
            '--runtime-source', str(self.runtime),
            '--runtime-binding', str(self.project / 'config/runtime-text-binding.json'),
            '--destination', str(self.destination)])

    def direct_ru_player_args(self):
        args = self.direct_source_args()
        args.player, args.source_only = True, False
        for key, value in (('runtime_build', self.nb),
                           ('mingw_root', self.mingw), ('sdl_root', self.sdl), ('wgpu_notices', self.notices)):
            setattr(args, key, value)
        for (key, *_), path in zip(port.RU_PACKAGES, self.ru_inputs):
            setattr(args, key, path)
        return args

    def test_ru_payload_changed_after_zip_is_refused_and_temp_removed(self):
        args = self.direct_ru_player_args()
        actual_verify = port.verify_archive
        before = set(Path(os.environ['AGENT_OUT_DIR']).glob('*.zip'))
        for source in self.ru_inputs:
            original = source.read_bytes()
            def change_after_real_verify(path):
                result = actual_verify(path)
                source.write_bytes(original + b'changed after ZIP verification')
                return result
            with self.subTest(source=source.name), mock.patch.object(port, 'verify_archive', side_effect=change_after_real_verify):
                with self.assertRaisesRegex(ValueError, 'changed during export'):
                    port.export(args)
                self.assertFalse(self.destination.exists())
                self.assertEqual(set(Path(os.environ['AGENT_OUT_DIR']).glob('*.zip')), before)
            source.write_bytes(original)

    def test_source_changed_after_zip_is_refused_and_temp_removed(self):
        args = self.direct_source_args()
        actual_verify = port.verify_archive
        before = set(Path(os.environ['AGENT_OUT_DIR']).glob('*.zip'))
        def change_after_real_verify(path):
            result = actual_verify(path)
            put(self.project, 'tools/package_port.py', '# changed after snapshot')
            return result
        with mock.patch.object(port, 'verify_archive', side_effect=change_after_real_verify):
            with self.assertRaisesRegex(ValueError, 'changed during export'):
                port.export(args)
        self.assertFalse(self.destination.exists())
        self.assertEqual(set(Path(os.environ['AGENT_OUT_DIR']).glob('*.zip')), before)

    def test_destination_created_between_check_and_publish_is_preserved(self):
        args = self.direct_source_args()
        actual_verify = port.verify_archive
        def concurrent_create(path):
            result = actual_verify(path)
            self.destination.write_bytes(b'concurrent owner sentinel')
            return result
        with mock.patch.object(port, 'verify_archive', side_effect=concurrent_create):
            with self.assertRaises(FileExistsError):
                port.export(args)
        self.assertEqual(self.destination.read_bytes(), b'concurrent owner sentinel')

    def test_verified_zip_is_published_without_copy_on_the_same_volume(self):
        args = self.direct_source_args()
        actual_verify = port.verify_archive
        observed = {}
        def verified(path):
            observed['file'] = path
            observed['stat'] = path.stat()
            return actual_verify(path)
        with mock.patch.object(port, 'verify_archive', side_effect=verified):
            result = port.export(args)
        final = self.destination.stat()
        self.assertEqual((final.st_dev, final.st_ino), (observed['stat'].st_dev, observed['stat'].st_ino))
        self.assertEqual(result['publication'], 'same-inode')
        self.assertFalse(observed['file'].exists())
        self.assertEqual(actual_verify(self.destination)['sha256'], result['sha256'])

    def test_verified_zip_publishes_without_copy_if_hardlinks_are_unavailable(self):
        if not (sys.platform.startswith('linux') or os.name == 'nt'):
            self.skipTest('exclusive rename implemented for Linux and Windows')
        with mock.patch.object(port.os, 'link', side_effect=OSError(errno.EOPNOTSUPP, 'no links')):
            result = port.export(self.direct_source_args())
        self.assertEqual(result['publication'], 'exclusive-rename')
        self.assertEqual(port.verify_archive(self.destination)['sha256'], result['sha256'])

    def test_zip_staging_uses_destination_volume_when_different(self):
        a, b = Path('/scratch'), Path('/output')
        with mock.patch.object(Path, 'stat', autospec=True,
                               side_effect=lambda path: mock.Mock(st_dev=1 if path == a else 2)):
            self.assertEqual(port._zip_work_dir(a, b / 'PLAYER.zip'), b)

    def test_safe_member_windows_aliases(self):
        for name in ['../x', '/x', 'C:/x', 'C:x', 'a\\b', 'a//b', 'a/./b', 'a/../b', 'a.', 'x/NUL.txt', 'x:y', 'a\x00b']:
            with self.subTest(name=name), self.assertRaises(ValueError):
                port.safe_name(name)


if __name__ == '__main__':
    unittest.main(verbosity=2)
):
                port.verify_archive(replacement)
            self.destination.unlink()

    def test_source_only_excludes_original_game_code_workbook_overlay_and_sdk(self):
        for name in ['private/game.iso', 'generated/unit_0000.cpp', 'native/smoke.at1ovl',
                     'localization/workbook.json', 'localization/translation-workbook.xlsx', 'tools/libps2game.a',
                     'assets/original.evd', 'tests/__pycache__/test.pyc',
                     'localization/ru-opening/opening.at1ru', 'localization/ru-opening/basic-ui.at1ui',
                     'native/hidden.at1ru', 'config/hidden.at1ui', 'private/SLPS_256.04', 'private/RPK.BIN',
                     'localization/retail-catalog.json', 'localization/ru-opening/basic-ui-ru.source-bound.json',
                     'localization/ru-opening/delivery/opening-ru.compiled.json', 'generated/table.cpp']:
            put(self.project, name, b'must-not-ship')
        put(self.project, 'tools/probe_portable.py', '# future independent relocation probe\n')
        put(self.project, 'localization/RU_OPENING.md', '# Separate translation kit and user-owned ISO required\n')
        result = self.call(source=True)
        self.assertEqual(result['kind'], 'source')
        with zipfile.ZipFile(self.destination) as archive:
            names = set(archive.namelist())
            self.assertIn('tools/package_port.py', names)
            self.assertIn('tools/probe_portable.py', names)
            for name in ('at1_text_bootstrap.cpp', 'at1_text_overlay.cpp'):
                self.assertIn('native/' + name, names)
                self.assertNotIn('upstream/runtime/runtime/src/' + name, names)
            for name in port.RU_NATIVE_FILES:
                public, staged = 'native/' + name, port.runtime_native_path(name)
                self.assertIn(public, names)
                if public != staged:
                    self.assertIn('upstream/runtime/' + staged, names)
                else:
                    retired = port._NATIVE_SOURCES.native_mirrors(name)[public]
                    self.assertNotIn('upstream/runtime/' + retired, names)
            self.assertIn('localization/RU_OPENING.md', names)
            self.assertIn(b'separately supplied translation kit', archive.read('SOURCE-BUILD.md'))
            self.assertFalse(any(n.startswith('upstream/gs/') for n in names))
            self.assertNotIn('localization/workbook.json', names)
            self.assertFalse(any(Path(n).suffix in port.FORBIDDEN_SUFFIXES for n in names))
            self.assertFalse(any('/shadercache/' in n or n.startswith('private/') for n in names))
            self.assertEqual({n for n in names if n.startswith('localization/')},
                             {'localization/RU_OPENING.md', 'localization/README.md', port.PC_SETTINGS_TEXT_SAMPLE,
                              *port.CAMPAIGN_TARGETS, 'localization/ru-campaign/README.md'})

    def test_archive_path_traversal_refused(self):
        with zipfile.ZipFile(self.destination, 'w') as archive:
            archive.writestr('../escape', b'x')
        with self.assertRaisesRegex(ValueError, 'unsafe relative path'):
            port.verify_archive(self.destination)

    def test_archive_case_collision_refused(self):
        with zipfile.ZipFile(self.destination, 'w') as archive:
            archive.writestr('a.txt', b'x')
            archive.writestr('A.txt', b'x')
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            port.verify_archive(self.destination)

    def test_runtime_only_qmap_owner_in_source_and_player(self):
        staged = 'runtime/include/at1_qmap_atlas.hpp'
        for source in (True, False):
            with self.subTest(source=source):
                self.call(source=source)
                with zipfile.ZipFile(self.destination) as archive:
                    manifest = json.loads(archive.read('package-manifest.json'))
                    self.assertEqual(manifest['provenance']['runtime_source']['source_files'][staged],
                                     port.digest(self.runtime / staged))
                    self.assertNotIn('native/at1_qmap_atlas.hpp', manifest['provenance']['canonical_native_sources'])
                    self.assertEqual('upstream/runtime/' + staged in archive.namelist(), source)
                    if not source:
                        receipt = json.loads(archive.read('diagnostics/build/at1-resource-instrumentation.json'))
                        self.assertIn('0015CAB8', receipt['hooks'])
                if source:
                    bad = self.rewrite_archive({'upstream/runtime/' + staged: b'changed owner'})
                    error = 'complete runtime source binding mismatch'
                else:
                    # A self-consistent runtime identity without this owner may
                    # not attest a receipt containing the current Qmap hook.
                    def remove_owner(manifest):
                        del manifest['provenance']['runtime_source']['source_files'][staged]
                        rebind_archive_runtime(manifest)
                    bad = self.rewrite_archive({}, remove_owner)
                    error = 'native slice archive transform receipt mismatch: resource'
                with self.assertRaisesRegex(ValueError, error):
                    port.verify_archive(bad)
                self.destination.unlink()

    def test_archive_symlink_refused(self):
        with zipfile.ZipFile(self.destination, 'w') as archive:
            info = zipfile.ZipInfo('link')
            info.external_attr = (stat.S_IFLNK | 0o777) << 16
            archive.writestr(info, 'outside')
        with self.assertRaisesRegex(ValueError, 'unsafe/duplicate'):
            port.verify_archive(self.destination)

    def test_archive_tampered_member_hash_refused(self):
        self.call()
        replacement = self.root / 'tampered.zip'
        with zipfile.ZipFile(self.destination) as original, zipfile.ZipFile(replacement, 'w') as changed:
            for info in original.infolist():
                changed.writestr(info, b'tampered' if info.filename == 'assets/fonts/mplusrounded1c/MPLUSRounded1c-Medium.ttf' else original.read(info))
        with self.assertRaisesRegex(ValueError, 'archive content hash mismatch'):
            port.verify_archive(replacement)

    def test_archive_missing_embedded_player_even_if_manifest_rewritten_refused(self):
        self.call()
        replacement = self.root / 'missing.zip'
        with zipfile.ZipFile(self.destination) as original, zipfile.ZipFile(replacement, 'w') as changed:
            for info in original.infolist():
                if info.filename == 'ArTonelico.exe':
                    continue
                data = original.read(info)
                if info.filename == 'package-manifest.json':
                    manifest = json.loads(data)
                    del manifest['files']['ArTonelico.exe']
                    data = json.dumps(manifest).encode()
                changed.writestr(info, data)
        with self.assertRaisesRegex(ValueError, 'embedded Windows startup archive inventory mismatch'):
            port.verify_archive(replacement)

    def test_personalized_ini_is_archive_only_and_paths_are_not_read_or_copied(self):
        textures = 'Z:\\не существует\\SLUS-21445\\replacements'
        original = (self.project / 'config/launcher-defaults.ini').read_bytes()
        result = self.call('--textures', textures)
        self.assertEqual((self.project / 'config/launcher-defaults.ini').read_bytes(), original)
        with zipfile.ZipFile(self.destination) as archive:
            data = archive.read('config/launcher-defaults.ini')
            self.assertNotIn(b'iso=', data)
            self.assertIn(('textures=' + textures + '\n').encode(), data)
            self.assertNotIn(b'renderer=', data)
            self.assertFalse(any(Path(n).suffix.lower() == '.iso' or 'SLUS-21445' in n for n in archive.namelist()))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['files']['config/launcher-defaults.ini']['sha256'], hashlib.sha256(data).hexdigest())
            self.assertEqual(result['provenance']['personalized_ini_keys'], ['textures'])

    def test_personalized_native_hd_does_not_select_external_gs(self):
        self.hd_sources()
        texture = put(self.root, 'private HD pack/SLUS-21445/replacements/do-not-copy.png', b'invented private HD pixels')
        textures = str(texture.parent)
        original = (self.project / 'config/launcher-defaults.ini').read_bytes()
        pack_before = {p.relative_to(texture.parent).as_posix(): p.read_bytes()
                       for p in texture.parent.rglob('*') if p.is_file()}
        result = self.call('--textures', textures)
        self.assertEqual((self.project / 'config/launcher-defaults.ini').read_bytes(), original)
        self.assertEqual(result['provenance']['native_hd'], self.hd_stamp())
        self.assertEqual(result['provenance']['producer_receipts']['runtime'], port.binding(self.nb / 'build-receipt.json'))
        with zipfile.ZipFile(self.destination) as archive:
            data = archive.read('config/launcher-defaults.ini')
            ini = configparser.ConfigParser(interpolation=None)
            ini.read_string(data.decode())
            self.assertNotIn('renderer', ini['launcher'])
            self.assertEqual(ini['launcher']['textures'], textures)
            self.assertNotIn(b'renderer=pcsx2', data)
            self.assertFalse(any('SLUS-21445' in n or n.endswith('.png') for n in archive.namelist()))
            self.assertFalse(any(n.startswith(('native/', 'src/', 'upstream/')) for n in archive.namelist()))
            self.assertIn(b'BSD 2-Clause License', archive.read(HD_NOTICE))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['files']['config/launcher-defaults.ini']['sha256'], hashlib.sha256(data).hexdigest())
        self.assertEqual({p.relative_to(texture.parent).as_posix(): p.read_bytes()
                          for p in texture.parent.rglob('*') if p.is_file()}, pack_before)
        self.assertEqual(result['provenance']['personalized_ini_keys'], ['textures'])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_source_retains_optional_native_irx_dependency(self):
        # CMake's AT1_NATIVE_CRI_CONTROL and exported qualification tools refer
        # to this project-level subtree, not a sibling checkout or runtime vendor.
        expected = {
            'third_party/bozo_native_irx/CMakeLists.txt': b'# qualification library\n',
            'third_party/bozo_native_irx/runtime/audio/mixer.cpp': b'// native mixer\n',
            'third_party/bozo_native_irx/include/bozo/native/compiled_irx.h': b'#pragma once\n',
            'third_party/bozo_native_irx/recompile.py': b'# native IRX compiler\n',
            'third_party/bozo_native_irx/LICENSE': b'invented MIT license\n',
        }
        for name, data in expected.items():
            put(self.project, name, data)
        excluded = ('third_party/bozo_native_irx/generated/unit_0000.cpp',
                    'third_party/bozo_native_irx/cache.irx',
                    'third_party/bozo_native_irx/module.elf')
        for name in excluded:
            put(self.project, name, b'not source distribution input')
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name, data in expected.items():
                self.assertEqual(archive.read(name), data)
            self.assertFalse(set(excluded) & set(archive.namelist()))
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_source_retains_vendored_license_and_notice_files(self):
        # The real pinned WGPU headers have LICENSE.MIT and LICENSE.BSD-3-Clause.
        # Their legal texts must survive SOURCE export with non-source suffixes.
        expected = {}
        for name in ('LICENSE', 'LICENSE.MIT', 'LICENSE.BSD-3-Clause', 'LICENCE', 'COPYING.vendor', 'NOTICE'):
            relative = 'tests/vendor/wgpu-native/' + name
            expected[relative] = ('unchanged invented license ' + name + '\n').encode()
            put(self.project, relative, expected[relative])
        excluded = ('tests/vendor/wgpu-native/LICENSE.elf',
                    'tests/vendor/wgpu-native/NOTICE.dds',
                    'tests/private/LICENSE.MIT', 'localization/NOTICE')
        for name in excluded:
            put(self.project, name, b'private or non-source fixture')
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name, contents in expected.items():
                self.assertEqual(archive.read(name), contents)
            self.assertFalse(set(excluded) & set(archive.namelist()))
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])


    def test_native_hd_source_export_includes_complete_mirrors_shader_and_xxhash_notice(self):
        self.hd_sources()
        self.assertEqual(port.HD_NATIVE_SOURCES, HD_SOURCES)
        self.assertEqual(port.HD_SAMPLING_SOURCE, HD_SAMPLING)
        result = self.call(source=True)
        self.assertEqual(result['kind'], 'source')
        canonical = result['provenance']['canonical_native_sources']
        bound = result['provenance']['runtime_source']['source_files']
        with zipfile.ZipFile(self.destination) as archive:
            for public, staged in HD_SOURCES.items():
                with self.subTest(public=public):
                    expected = (PROJECT / public).read_bytes()
                    self.assertEqual(archive.read(public), expected)
                    self.assertEqual(archive.read('upstream/runtime/' + staged), expected)
                    self.assertEqual(canonical[public], hashlib.sha256(expected).hexdigest())
                    self.assertEqual(bound[staged], canonical[public])
            fragment = archive.read(HD_SAMPLING)
            self.assertEqual(fragment, (PROJECT / HD_SAMPLING).read_bytes())
            self.assertEqual(canonical[HD_SAMPLING], hashlib.sha256(fragment).hexdigest())
            self.assertNotIn('native/at1_hd_sampling.wgsl', archive.namelist())
            self.assertIn(b'runtime/src/gs/gpu/at1_hd_textures.cpp', archive.read('upstream/runtime/CMakeLists.txt'))
            header = archive.read('upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h')
            notice = archive.read(HD_NOTICE)
            self.assertEqual(notice, header[:header.index(b'*/') + 2] + b'\n')
            for required in (b'Copyright (C)', b'Yann Collet', b'BSD 2-Clause License',
                             b'Redistribution and use', b'IN NO EVENT'):
                self.assertIn(required, notice)
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['files'][HD_NOTICE],
                             {'size': len(notice), 'sha256': hashlib.sha256(notice).hexdigest()})
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_native_hd_source_archive_requires_complete_inventory_even_if_manifest_rewritten(self):
        self.hd_sources()
        self.call(source=True)
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        members = (*HD_SOURCES, HD_SAMPLING,
                   *('upstream/runtime/' + staged for staged in HD_SOURCES.values()),
                   'upstream/runtime/' + HD_SHADER)
        for member in dict.fromkeys(members):
            with self.subTest(member=member):
                # Includes the former accepted omissions: canonical replacement
                # stream and staged textures.cpp, with honest ZIP membership.
                replacement = self.rewrite_archive({member: None})
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch') as caught:
                    port.verify_archive(replacement)
                self.assertIn(member, str(caught.exception))

    def test_native_hd_archive_requires_xxhash_notice_even_if_manifest_rewritten(self):
        self.hd_sources()
        for source in (True, False):
            with self.subTest(kind='source' if source else 'player'):
                self.call(source=source)
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                replacement = self.rewrite_archive({HD_NOTICE: None})
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch') as caught:
                    port.verify_archive(replacement)
                self.assertIn(HD_NOTICE, str(caught.exception))
                self.destination.unlink()

    def test_native_hd_player_archive_requires_exact_producer_provenance(self):
        self.hd_sources()
        self.call()
        self.assertEqual(port.verify_archive(self.destination)['provenance']['native_hd'], self.hd_stamp())
        mutations = (
            ('missing', lambda p: p.pop('native_hd')),
            ('incomplete inventory', lambda p: p['native_hd']['source_files'].pop('upstream/runtime/runtime/src/gs/gpu/pcsx2_replacement_key.hpp')),
            ('wrong backend', lambda p: p['native_hd'].update(backend='pcsx2')),
            ('wrong environment', lambda p: p['native_hd'].update(environment='PS2_TEXTURES')),
            ('stale hash', lambda p: p['native_hd']['source_files'].update({HD_SAMPLING: '0' * 64})),
        )
        for label, mutate in mutations:
            with self.subTest(provenance=label):
                replacement = self.rewrite_archive({}, lambda m: mutate(m['provenance']))
                with self.assertRaisesRegex(ValueError, 'archive native HD producer/source mismatch'):
                    port.verify_archive(replacement)

    def test_native_hd_source_archive_rejects_rehashed_modules_sampler_and_cmake(self):
        self.hd_sources()
        self.call(source=True)
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        fragment = (self.project / HD_SAMPLING).read_bytes()
        cases = (
            ('upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp', b'// rehashed changed canonical stream\n',
             'archive complete runtime source binding mismatch'),
            ('upstream/runtime/' + HD_SOURCES['upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp'], b'// rehashed changed staged textures\n',
             'archive complete runtime source binding mismatch'),
            (HD_SAMPLING, fragment + b'\n// rehashed changed canonical sampler\n',
             'archive complete runtime source binding mismatch'),
            ('upstream/runtime/' + HD_SHADER, b'// no embedded HD sampler\n',
             'archive complete runtime source binding mismatch'),
            ('upstream/runtime/' + HD_SHADER, fragment + b'\n' + fragment,
             'archive complete runtime source binding mismatch'),
            ('upstream/runtime/CMakeLists.txt', b'# HD module not consumed\n',
             'archive complete runtime source binding mismatch'),
        )
        for member, data, error in cases:
            with self.subTest(member=member, error=error):
                replacement = self.rewrite_archive({member: data})
                with self.assertRaisesRegex(ValueError, error):
                    port.verify_archive(replacement)

    def test_complete_profile_requires_hd_even_without_texture_pack(self):
        for staged in HD_SOURCES.values():
            (self.runtime / staged).unlink()
        self.rebind_runtime_receipt()
        for source, extra in ((False, ()), (False, ('--textures', 'Z:/not present/replacements')), (True, ())):
            with self.subTest(source=source, extra=extra):
                result = self.call(*extra, source=source, success=False)
                self.assertIn('missing regular input', result['error'])
                self.assertFalse(self.destination.exists())

    def test_native_hd_missing_or_tampered_modules_refused_with_honest_source_bindings(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        cases = (
            (self.project, 'upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp', None, 'missing regular input'),
            (self.project, 'upstream/runtime/runtime/src/gs/gpu/pcsx2_replacement_key.hpp', b'// changed key\n', 'canonical native/runtime source mismatch'),
            (self.runtime, HD_SOURCES['upstream/runtime/runtime/src/gs/gpu/at1_hd_gpu.inc'], None, 'missing regular input'),
            (self.runtime, HD_SOURCES['upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp'], b'// changed staged module\n', 'canonical native/runtime source mismatch'),
            (self.project, HD_SAMPLING, None, 'missing regular input'),
        )
        for root, name, replacement, error in cases:
            path = root / name
            original = path.read_bytes()
            with self.subTest(root=root.name, name=name):
                if replacement is None:
                    path.unlink()
                else:
                    path.write_bytes(original + replacement)
                # Admit the source snapshot honestly first: otherwise the generic
                # dirty-tree guard masks the optional-complete HD mirror check.
                self.rebind_runtime_receipt()
                self.refused(error, source=True)
                path.write_bytes(original)
                self.rebind_runtime_receipt()

    def test_native_hd_binding_omission_refused_and_committed_source_retained(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        staged = HD_SOURCES['upstream/runtime/runtime/src/gs/gpu/replacement_stream.hpp']
        cfg_path = self.project / 'config/runtime-text-binding.json'
        original = cfg_path.read_bytes()
        cfg = json.loads(original)
        del cfg['files'][staged]
        json_put(self.project, 'config/runtime-text-binding.json', cfg)
        self.refused('source file inventory drift', source=True)
        cfg_path.write_bytes(original)
        self.git(self.runtime, 'add', staged)
        self.git(self.runtime, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'tracked HD stream')
        self.rebind_runtime_receipt()
        result = self.call('--check', source=True)
        self.assertEqual(result['provenance']['runtime_source']['source_files'][staged], port.digest(self.runtime / staged))

    def test_native_hd_player_requires_exact_current_producer_stamp_even_without_personalization(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['provenance']['native_hd'], self.hd_stamp())
        stamp = self.hd_stamp()
        mutations = (
            ('missing', lambda r: r.pop('native_hd')),
            ('incomplete inventory', lambda r: r['native_hd']['source_files'].pop('upstream/runtime/runtime/src/gs/gpu/pcsx2_replacement_key.hpp')),
            ('wrong backend', lambda r: r['native_hd'].update(backend='pcsx2')),
            ('wrong environment', lambda r: r['native_hd'].update(environment='PS2_TEXTURES')),
        )
        for label, mutate in mutations:
            self.native_receipt['native_hd'] = json.loads(json.dumps(stamp))
            mutate(self.native_receipt)
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(stamp=label):
                self.refused('native HD producer receipt/source mismatch')
        # An honest new matching source pair + refreshed runtime identity does
        # not bless an old HD stamp. Refreshing that stamp is the passing control.
        self.native_receipt['native_hd'] = stamp
        public = 'upstream/runtime/runtime/src/gs/gpu/at1_hd_textures.cpp'
        data = (self.project / public).read_bytes() + b'\n// new reviewed HD source\n'
        put(self.project, public, data)
        put(self.runtime, HD_SOURCES[public], data)
        self.native_receipt['canonical_native_sources'][public] = port.digest(self.project / public)
        self.rebind_runtime_receipt()
        self.refused('native HD producer receipt/source mismatch')
        self.native_receipt['native_hd'] = self.hd_stamp()
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.assertEqual(self.call('--check')['provenance']['native_hd'], self.hd_stamp())

    def test_native_hd_embedded_shader_and_cmake_mismatches_refused_after_rebinding(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        fragment = (self.project / HD_SAMPLING).read_bytes()
        cases = (
            (HD_SHADER, b'// no embedded HD sampler\n', 'canonical native/runtime source mismatch'),
            (HD_SHADER, fragment + b'\n' + fragment, 'canonical native/runtime source mismatch'),
            ('CMakeLists.txt', b'# HD module not consumed\n', 'native source absent from runtime CMake consumer'),
        )
        for name, data, error in cases:
            path = self.runtime / name
            original = path.read_bytes()
            with self.subTest(consumer=name, error=error):
                path.write_bytes(data)
                self.rebind_runtime_receipt()
                self.refused(error, source=True)
                path.write_bytes(original)
                self.rebind_runtime_receipt()

    def test_native_hd_missing_xxhash_notice_refused_even_with_matching_mirrors_and_stamp(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        public = 'upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h'
        data = b'/* xxHash copyright, but missing the BSD license */\n'
        put(self.project, public, data)
        put(self.runtime, HD_SOURCES[public], data)
        self.native_receipt['native_hd'] = self.hd_stamp()
        self.rebind_runtime_receipt()
        self.refused('missing xxHash BSD notice', source=True)

    def test_personalized_ini_rejects_newline_injection(self):
        self.hd_sources()
        for value in ['textures\nprofile=steam-deck', 'textures\rprofile=oops', 'x\u2028key=value', ' textures', 'textures ', '']:
            with self.subTest(value=value):
                result = self.call('--textures', value, success=False)
                self.assertIn('unsafe --textures', result['error'])
                self.assertFalse(self.destination.exists())

    def test_source_never_personalized(self):
        result = self.call('--textures', 'own-textures', source=True, success=False)
        self.assertIn('PLAYER-only', result['error'])
        self.assertFalse(self.destination.exists())
        with self.assertRaises(SystemExit):
            port.parser().parse_args(['--source-only', '--renderer', 'native'])

    def test_ru_player_explicit_pair_exact_paths_hashes_and_japanese_defaults(self):
        original = (self.project / 'config/launcher-defaults.ini').read_bytes()
        result = self.call(*self.ru_flags())
        self.assertEqual(result['status'], 'exported')
        expected = {'localization/ru-opening/opening.at1ru': self.ru_inputs[0],
                    'localization/ru-opening/basic-ui.at1ui': self.ru_inputs[1]}
        with zipfile.ZipFile(self.destination) as archive:
            self.assertEqual({n for n in archive.namelist() if n.endswith(('.at1ru', '.at1ui'))}, set(expected))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['provenance']['ru_player_packages'], {n: port.binding(p) for n, p in expected.items()})
            for name, path in expected.items():
                self.assertEqual(archive.read(name), path.read_bytes())
                self.assertEqual(manifest['files'][name], port.binding(path))
            ini = configparser.ConfigParser(interpolation=None)
            ini.read_string(archive.read('config/launcher-defaults.ini').decode())
            self.assertEqual(ini['launcher']['language'], 'japanese')
            self.assertEqual(ini['launcher']['text_package'], '')
            self.assertEqual(ini['launcher']['ui_text_package'], '')
            self.assertIn(b'embedded original source bytes', archive.read('NOTICES.md'))
            self.assertNotIn('Launch-Russian.cmd', archive.namelist())
        self.assertEqual((self.project / 'config/launcher-defaults.ini').read_bytes(), original)
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_ru_pair_required_and_source_never_accepts_private_payload_inputs(self):
        flags = self.ru_flags()
        for extra in (flags[:2], flags[2:]):
            with self.subTest(extra=extra):
                result = self.call(*extra, success=False)
                self.assertIn('must be supplied together', result['error'])
                self.assertFalse(self.destination.exists())
        for extra in (flags[:2], flags[2:], flags):
            with self.subTest(source_extra=extra):
                result = self.call(*extra, source=True, success=False)
                self.assertIn('PLAYER-only', result['error'])
                self.assertFalse(self.destination.exists())

    def test_ru_check_is_read_only(self):
        before = {p.relative_to(self.root).as_posix(): port.binding(p) for p in self.root.rglob('*') if p.is_file()}
        result = self.call(*self.ru_flags(), '--check')
        self.assertEqual(result['status'], 'checked-only')
        self.assertEqual(set(result['provenance']['ru_player_packages']),
                         {'localization/ru-opening/opening.at1ru', 'localization/ru-opening/basic-ui.at1ui'})
        self.assertFalse(result['archive_created'])
        self.assertEqual({p.relative_to(self.root).as_posix(): port.binding(p) for p in self.root.rglob('*') if p.is_file()}, before)

    def test_ru_bad_magic_versions_and_short_input_refused(self):
        for path, bad_headers in zip(self.ru_inputs, ((b'AT1RU01\0', b'AT1RU02\0', b'AT1RU03x'),
                                                     (b'AT1UI02\0', b'AT1RU03\0', b'AT1UI01x'))):
            original = path.read_bytes()
            for bad in bad_headers:
                with self.subTest(path=path.name, magic=bad):
                    path.write_bytes(bad + b'invented body')
                    result = self.call(*self.ru_flags(), success=False)
                    self.assertIn('magic mismatch', result['error'])
                    self.assertFalse(self.destination.exists())
            for short in (b'', original[:7]):
                with self.subTest(path=path.name, length=len(short)):
                    path.write_bytes(short)
                    result = self.call(*self.ru_flags(), success=False)
                    self.assertIn('size bound', result['error'])
            path.write_bytes(original)

    def test_ru_reader_size_bounds_and_nonregular_inputs_refused(self):
        for path, (_, _, magic, limit) in zip(self.ru_inputs, port.RU_PACKAGES):
            original = path.read_bytes()
            with self.subTest(path=path.name):
                # Sparse fixture: prove the inclusive bound without copying MiB.
                with path.open('r+b') as stream:
                    stream.truncate(limit)
                self.assertEqual(port.ru_package(path, magic, limit), path)
                with path.open('r+b') as stream:
                    stream.truncate(limit + 1)
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('size bound', result['error'])
                path.unlink()
                path.mkdir()
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('regular RU package input required', result['error'])
                path.rmdir()
                os.mkfifo(path)
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('regular RU package input required', result['error'])
                path.unlink()
                path.write_bytes(original)
        self.assertFalse(self.destination.exists())

    def test_ru_missing_and_symlink_inputs_refused(self):
        for path in self.ru_inputs:
            original = path.read_bytes()
            with self.subTest(path=path.name):
                path.unlink()
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('No such file', result['error'])
                target = put(self.root, 'real ' + path.name, original)
                path.symlink_to(target)
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('symlink RU package input refused', result['error'])
                path.unlink()
                path.write_bytes(original)
        linked = self.root / 'linked RU inputs'
        linked.symlink_to(self.ru_inputs[0].parent, target_is_directory=True)
        flags = self.ru_flags()
        flags[1] = str(linked / self.ru_inputs[0].name)
        result = self.call(*flags, success=False)
        self.assertIn('symlink RU package input refused', result['error'])
        self.assertFalse(self.destination.exists())

    def test_ru_defaults_may_not_auto_enable_translation(self):
        path = self.project / 'config/launcher-defaults.ini'
        original = path.read_text()
        for key, value in (('language', 'ru-opening'), ('text_package', 'localization/ru-opening/opening.at1ru'),
                           ('ui_text_package', 'localization/ru-opening/basic-ui.at1ui')):
            with self.subTest(key=key):
                path.write_text(original.replace('\n' + key + '=' + ('japanese' if key == 'language' else '') + '\n',
                                                 '\n' + key + '=' + value + '\n'))
                result = self.call(*self.ru_flags(), success=False)
                self.assertIn('must keep japanese', result['error'])
        path.write_text(original)

    def test_ru_canonical_module_drift_and_missing_public_source_refused(self):
        for name in port.RU_NATIVE_FILES:
            path = self.project / 'native' / name
            original = path.read_bytes()
            with self.subTest(name=name):
                path.write_bytes(original + b'changed canonical')
                direct = port.runtime_native_path(name) == 'native/' + name
                if direct:
                    self.refused('complete native producer/source inventory mismatch')
                else:
                    self.refused('canonical native/runtime source mismatch', source=True)
                path.unlink()
                self.refused('canonical native/runtime source missing' if direct else 'missing regular input', source=True)
                path.write_bytes(original)

    def test_ru_missing_staged_module_even_after_source_rebinding_refused(self):
        for name in port.RU_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if public == staged:
                path = self.runtime / 'CMakeLists.txt'
                original = path.read_bytes()
                marker = port._NATIVE_SOURCES.direct_cmake_source(public).encode()
                self.assertIn(marker, original)
                with self.subTest(name=name):
                    path.write_bytes(original.replace(marker, b''))
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    self.refused('native source absent from runtime CMake consumer', source=True)
                    path.write_bytes(original)
            else:
                path = self.runtime / staged
                original = path.read_bytes()
                with self.subTest(name=name):
                    path.unlink()
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    self.refused('missing regular input', source=True)
                    path.write_bytes(original)
        self.bind_source(self.runtime, 'runtime-text-binding')

    def test_ru_source_binding_omission_and_staged_tamper_refused(self):
        cfg_path = self.project / 'config/runtime-text-binding.json'
        original_cfg = cfg_path.read_bytes()
        for name in port.RU_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged == 'native/' + name:
                with self.subTest(name=name):
                    retired = put(self.runtime, port._NATIVE_SOURCES.native_mirrors(name)['native/' + name], 'retired source')
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    self.refused('retired native runtime mirror in source binding', source=True)
                    retired.unlink()
                    cfg_path.write_bytes(original_cfg)
                continue
            path = self.runtime / staged
            original = path.read_bytes()
            with self.subTest(name=name):
                cfg = json.loads(original_cfg)
                del cfg['files'][staged]
                json_put(self.project, 'config/runtime-text-binding.json', cfg)
                self.refused('source file inventory drift', source=True)
                cfg_path.write_bytes(original_cfg)
                path.write_bytes(original + b'tampered staged source')
                self.refused('source content drift', source=True)
                path.write_bytes(original)

    def test_partial_runtime_without_ui_modules_is_refused_for_both_package_kinds(self):
        for name in port.RU_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        self.rebind_runtime_receipt()
        for source in (False, True):
            with self.subTest(source=source):
                self.refused('missing regular input', source=source)

    def test_ru_archive_missing_pair_member_even_if_manifest_rewritten_refused(self):
        self.call(*self.ru_flags())
        for _, name, *_ in port.RU_PACKAGES:
            with self.subTest(name=name):
                replacement = self.rewrite_archive({name: None})
                with self.assertRaisesRegex(ValueError, 'paired RU PLAYER packages missing'):
                    port.verify_archive(replacement)

    def test_source_archive_rejects_ru_and_generated_game_members_even_if_hashed(self):
        self.call(source=True)
        for name in ('localization/ru-opening/opening.at1ru', 'localization/ru-opening/basic-ui.at1ui',
                     'localization/retail-catalog.json', 'localization/ru-opening/basic-ui-ru.source-bound.json',
                     'native/unit_00AF.cpp', 'upstream/runtime/table.cpp', 'original.elf', 'RPK.BIN'):
            with self.subTest(name=name):
                replacement = self.rewrite_archive({name: b'must-not-ship'})
                with self.assertRaisesRegex(ValueError, 'archive complete runtime source inventory mismatch' if name.startswith('upstream/runtime/') else 'non-source archive member'):
                    port.verify_archive(replacement)

    def test_source_archive_requires_full_ru_module_inventory_and_binding(self):
        self.call(source=True)
        for name in port.RU_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            members = (public,) if public == staged else (public, 'upstream/runtime/' + staged)
            for member in members:
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'tampered but rehashed'})
                    with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                        port.verify_archive(replacement)

    def test_source_export_refuses_ru_or_generated_members_in_upstream_roster(self):
        for name in ('runtime/opening.at1ru', 'runtime/basic-ui.at1ui', 'runtime/unit_000A.cpp', 'runtime/table.cpp'):
            with self.subTest(name=name):
                path = put(self.runtime, name, 'must-not-ship')
                self.bind_source(self.runtime, 'runtime-text-binding')
                self.refused('non-source upstream member', source=True)
                path.unlink()
        self.bind_source(self.runtime, 'runtime-text-binding')

    def name_sources(self, hooks=False):
        """The shared fixture already stages the complete current profile."""
        self.assertTrue(self.complete_native_profile)

    def system_sources(self, hooks=False):
        """The shared fixture already stages the complete current profile."""
        self.assertTrue(self.complete_native_profile)

    def test_system_modules_are_required_without_bundling_russian_payload(self):
        self.assertEqual(port.SYSTEM_UI_FILES, ('at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp',
                         'at1_text_renderer.hpp', 'at1_ui_coordinates.hpp', 'at1_window_ui.hpp', 'at1_pc_settings_model.hpp'))
        self.assertEqual(port.runtime_native_path('at1_native_ui_bridge.hpp'), 'runtime/src/gs/gpu/at1_native_ui_bridge.hpp')
        for source in (False, True):
            with self.subTest(source=source):
                result = self.call(source=source)
                self.assertTrue({'native/' + n for n in port.SYSTEM_NATIVE_FILES} <= set(result['provenance']['canonical_native_sources']))
                self.assertEqual('system_menu_hooks' in result['provenance'], not source)
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                self.destination.unlink()

    def test_system_runtime_cannot_omit_shared_ui_modules(self):
        for name in port.RU_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        self.rebind_runtime_receipt()
        for source in (False, True):
            with self.subTest(source=source):
                self.refused('missing regular input', source=source)

    def test_system_source_and_player_export_bind_the_pair_and_ui_ownership(self):
        self.system_sources(hooks=True)
        source = self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name in port.SYSTEM_NATIVE_FILES:
                public, staged = 'native/' + name, port.runtime_native_path(name)
                self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                 port.digest(self.project / public))
                if public == staged:
                    self.assertNotIn('upstream/runtime/runtime/src/' + name, archive.namelist())
                else:
                    self.assertEqual(archive.read(public), archive.read('upstream/runtime/' + staged))
                    self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                     source['provenance']['runtime_source']['source_files'][staged])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        self.destination.unlink()
        player = self.call()
        expected = {port.runtime_native_path(n): player['provenance']['canonical_native_sources']['native/' + n]
                    for n in port.SYSTEM_UI_FILES}
        self.assertEqual(player['provenance']['system_menu_hooks'], {'staged_module_sources': expected})
        with zipfile.ZipFile(self.destination) as archive:
            record = json.loads(archive.read('diagnostics/build/at1-ui-instrumentation.json'))
        self.assertEqual(set(record['module_sources']), {'native/' + n for n in (
            'at1_ui_text.cpp', 'at1_ui_text.hpp', 'at1_input_prompts.cpp', 'at1_input_prompts.hpp', 'at1_text_layout.hpp',
            'at1_help_layout.hpp',
            *port.SYSTEM_UI_FILES)})
        bridge = 'native/at1_native_ui_bridge.hpp'
        self.assertIn(bridge, player['provenance']['canonical_native_sources'])
        self.assertNotIn(bridge, record['module_sources'])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_system_missing_or_changed_public_and_staged_modules_refuse_export(self):
        self.system_sources(hooks=True)
        for name in port.SYSTEM_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if public == staged:
                path = self.project / public
                original = path.read_bytes()
                path.write_bytes(original + b'changed')
                self.refused('complete native producer/source inventory mismatch')
                path.unlink()
                self.refused('canonical native/runtime source missing', source=True)
                path.write_bytes(original)
                continue
            for root, relative in ((self.project, public), (self.runtime, staged)):
                path = root / relative
                original = path.read_bytes()
                for source in (False, True):
                    with self.subTest(name=name, root=root.name, source=source):
                        try:
                            path.unlink()
                            self.refused('missing regular input' if root == self.project else 'source file inventory drift', source=source)
                            path.write_bytes(original + b'changed')
                            self.refused('canonical native/runtime source mismatch' if root == self.project
                                         else 'source content drift', source=source)
                        finally:
                            path.write_bytes(original)

    def test_system_partial_staging_still_requires_pair_after_rebinding(self):
        self.system_sources()
        for name in port.SYSTEM_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if public == staged:
                path = self.runtime / 'CMakeLists.txt'
                original = path.read_bytes()
                path.write_bytes(original.replace(port._NATIVE_SOURCES.direct_cmake_source(public).encode(), b''))
                error = 'native source absent from runtime CMake consumer'
            else:
                path = self.runtime / staged
                original = path.read_bytes()
                path.unlink()
                error = 'missing regular input'
            self.rebind_runtime_receipt()
            for source in (False, True):
                with self.subTest(name=name, source=source):
                    self.refused(error, source=source)
            path.write_bytes(original)
        self.rebind_runtime_receipt()

    def test_system_runtime_cmake_consumer_is_required_even_after_rebinding(self):
        self.system_sources()
        put(self.runtime, 'CMakeLists.txt', '# staged pair is not compiled\n')
        self.rebind_runtime_receipt()
        for source in (False, True):
            with self.subTest(source=source):
                self.refused('native source absent from runtime CMake consumer', source=source)

    def test_system_cmake_reference_requires_whole_absent_pair_after_rebinding(self):
        self.system_sources()
        for name in port.SYSTEM_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        self.rebind_runtime_receipt()
        for remove_public in (False, True):
            if remove_public:
                for name in port.SYSTEM_NATIVE_FILES:
                    (self.project / 'native' / name).unlink()
            for source in (False, True):
                with self.subTest(remove_public=remove_public, source=source):
                    self.refused('missing regular input', source=source)

    def test_system_ui_receipt_requires_modules_even_when_staged_claims_are_removed(self):
        self.system_sources(hooks=True)
        for name in port.SYSTEM_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        for name in port.SYSTEM_UI_FILES:
            self.native_receipt['ui_text_hooks']['staged_module_sources'].pop(port.runtime_native_path(name))
        put(self.runtime, 'CMakeLists.txt', '# System staging and CMake reference both removed\n')
        self.rebind_runtime_receipt()
        self.refused('missing regular input')

    def test_system_ui_producer_requires_matching_module_hashes_and_ownership(self):
        self.system_sources(hooks=True)
        generated = Path(self.native_receipt['generated'])
        receipt_path = generated / 'at1-ui-instrumentation.json'
        record = json.loads(receipt_path.read_text())
        original = json.loads(json.dumps(self.native_receipt))
        mutations = [
            (lambda r, n: r.pop('system_widgets'), 'System UI producer module inventory mismatch'),
            (lambda r, n: n['ui_text_hooks'].pop('staged_module_sources'), 'System UI producer module inventory mismatch'),
            (lambda r, n: n['ui_text_hooks'].update(staged_module_sources=None), 'System UI producer module inventory mismatch'),
        ]
        for name in port.SYSTEM_UI_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            mutations.extend([
                (lambda r, n, p=public: r['module_sources'].pop(p), 'System UI producer module inventory mismatch'),
                (lambda r, n, s=staged: n['ui_text_hooks']['staged_module_sources'].update({s: '0' * 64}),
                 'System UI producer module inventory mismatch'),
            ])
        for name in port.SYSTEM_NATIVE_FILES:
            mutations.append((lambda r, n, p='native/' + name: n['canonical_native_sources'].pop(p),
                              'complete native producer/source inventory mismatch'))
        for mutate, error in mutations:
            changed = json.loads(json.dumps(record))
            self.native_receipt = json.loads(json.dumps(original))
            mutate(changed, self.native_receipt)
            json_put(generated, receipt_path.name, changed)
            self.native_receipt['ui_text_hooks']['receipt'].update(port.binding(receipt_path))
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(error=error, producer=self.native_receipt['ui_text_hooks']):
                self.refused(error)

    def test_system_source_archive_rejects_missing_or_rehashed_mirrors_and_bindings(self):
        self.system_sources()
        self.call(source=True)
        for name in port.SYSTEM_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            for member in ((public,) if public == staged else (public, 'upstream/runtime/' + staged)):
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'changed but rehashed'})
                    with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                        port.verify_archive(replacement)
            mutations = [lambda m, p=public: m['provenance']['canonical_native_sources'].pop(p)]
            if public != staged:
                mutations.append(lambda m, s=staged: m['provenance']['runtime_source']['source_files'].pop(s))
            for mutate in mutations:
                replacement = self.rewrite_archive({}, mutate)
                with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                    port.verify_archive(replacement)
        cmake = b'# complete sources do not compile the System consumer\n'
        def rebind_cmake(manifest):
            manifest['provenance']['runtime_source']['source_files']['CMakeLists.txt'] = hashlib.sha256(cmake).hexdigest()
            rebind_archive_runtime(manifest)
        replacement = self.rewrite_archive({'upstream/runtime/CMakeLists.txt': cmake}, rebind_cmake)
        with self.assertRaisesRegex(ValueError, 'archive native CMake consumer missing'):
            port.verify_archive(replacement)

    def test_system_source_archive_cmake_requires_pair_after_all_module_evidence_is_removed(self):
        self.system_sources()
        self.call(source=True)
        removed = {}
        for name in port.SYSTEM_NATIVE_FILES:
            removed['native/' + name] = None
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                removed['upstream/runtime/' + staged] = None
        def erase_module_evidence(manifest):
            for name in port.SYSTEM_NATIVE_FILES:
                manifest['provenance']['canonical_native_sources'].pop('native/' + name)
                staged = port.runtime_native_path(name)
                if staged != 'native/' + name:
                    manifest['provenance']['runtime_source']['source_files'].pop(staged)
            rebind_archive_runtime(manifest)
        replacement = self.rewrite_archive(removed, erase_module_evidence)
        with self.assertRaisesRegex(ValueError, 'archive complete native source inventory mismatch'):
            port.verify_archive(replacement)

    def test_system_player_archive_requires_bound_ui_ownership(self):
        self.system_sources(hooks=True)
        self.call()
        for name in port.SYSTEM_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            mutations = [
                (lambda m, p='native/' + name: m['provenance']['canonical_native_sources'].pop(p),
                 'archive complete native source inventory mismatch')]
            if staged != 'native/' + name:
                mutations.append((lambda m, s=staged: m['provenance']['runtime_source']['source_files'].pop(s),
                                  'complete source-tree/modified-file disagreement'))
            if name in port.SYSTEM_UI_FILES:
                mutations.append(
                    (lambda m, s=staged: m['provenance']['system_menu_hooks']['staged_module_sources'].pop(s),
                     'System UI producer module inventory mismatch'))
            for mutate, error in mutations:
                with self.subTest(name=name, error=error):
                    replacement = self.rewrite_archive({}, mutate)
                    with self.assertRaisesRegex(ValueError, error):
                        port.verify_archive(replacement)
        replacement = self.rewrite_archive({}, lambda m: m['provenance'].pop('system_menu_hooks'))
        with self.assertRaisesRegex(ValueError, 'System UI producer module inventory mismatch'):
            port.verify_archive(replacement)
        member = 'diagnostics/build/at1-ui-instrumentation.json'
        with zipfile.ZipFile(self.destination) as archive:
            record = json.loads(archive.read(member))
        record.pop('system_widgets')
        replacement = self.rewrite_archive({member: json.dumps(record).encode()},
            lambda m: m['provenance']['native_pipeline']['ui_text'].update(receipt=m['files'][member]))
        with self.assertRaisesRegex(ValueError, 'System UI producer module inventory mismatch'):
            port.verify_archive(replacement)

    def test_name_source_and_player_exports_bind_the_current_modules_and_hooks(self):
        self.name_sources(hooks=True)
        source = self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            names = set(archive.namelist())
            self.assertTrue(set(port.NAME_SOURCE_TOOLS) <= names)
            for name in port.NAME_NATIVE_FILES:
                public, staged = 'native/' + name, port.runtime_native_path(name)
                self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                 port.digest(self.project / public))
                if public == staged:
                    self.assertNotIn('upstream/runtime/runtime/src/' + name, names)
                else:
                    self.assertEqual(archive.read(public), archive.read('upstream/runtime/' + staged))
                    self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                     source['provenance']['runtime_source']['source_files'][staged])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        self.destination.unlink()
        player = self.call()
        hooks = player['provenance']['name_text_hooks']
        self.assertEqual(hooks['script'], port.binding(self.project / 'tools/instrument_name_text_units.py'))
        self.assertEqual(hooks['staged_module_sources'], self.native_receipt['name_text_hooks']['staged_module_sources'])
        self.assertTrue(all(isinstance(value, str) for value in hooks['staged_module_sources'].values()))
        with zipfile.ZipFile(self.destination) as archive:
            self.assertFalse(any(n.startswith(('native/', 'upstream/')) for n in archive.namelist()))
            self.assertNotIn('/historical/', archive.read('package-manifest.json').decode())
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_name_missing_and_tampered_public_or_staged_sources_refuse_both_exports(self):
        self.name_sources(hooks=True)
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        for name in port.NAME_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if public == staged:
                path = self.project / public
                original = path.read_bytes()
                path.write_bytes(original + b'tampered')
                self.refused('complete native producer/source inventory mismatch')
                path.unlink()
                self.refused('canonical native/runtime source missing', source=True)
                path.write_bytes(original)
                continue
            for root, relative in ((self.project, public), (self.runtime, staged)):
                path = root / relative
                original = path.read_bytes()
                for source in (False, True):
                    with self.subTest(name=name, root=root.name, source=source):
                        try:
                            path.unlink()
                            self.refused('missing regular input' if root == self.project else 'source file inventory drift', source=source)
                            path.write_bytes(original + b'tampered')
                            self.refused('canonical native/runtime source mismatch' if root == self.project
                                         else 'source content drift', source=source)
                        finally:
                            path.write_bytes(original)

    def test_name_one_sided_sources_refuse_even_with_fresh_source_binding(self):
        self.name_sources()
        for root, names in ((self.project, ['native/' + n for n in port.NAME_NATIVE_FILES]),
                            (self.runtime, [port.runtime_native_path(n) for n in port.NAME_NATIVE_FILES
                                            if port.runtime_native_path(n) != 'native/' + n])):
            originals = {n: (root / n).read_bytes() for n in names}
            for missing in ([n] for n in names):
                with self.subTest(root=root.name, missing=missing):
                    for n in missing:
                        (root / n).unlink()
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    error = 'canonical native/runtime source missing' if missing == ['native/at1_name_text.cpp'] else 'missing regular input'
                    self.refused(error, source=True)
                    for n in missing:
                        put(root, n, originals[n])
            # Removing the whole side must not turn the optional feature off.
            for n in names:
                (root / n).unlink()
            self.bind_source(self.runtime, 'runtime-text-binding')
            self.refused('missing regular input', source=True)
            for n in names:
                put(root, n, originals[n])
        self.bind_source(self.runtime, 'runtime-text-binding')

    def test_name_binding_omission_refused_and_committed_source_retained(self):
        self.name_sources()
        cfg_path = self.project / 'config/runtime-text-binding.json'
        original_cfg = cfg_path.read_bytes()
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            if staged == 'native/' + name:
                retired = put(self.runtime, 'runtime/src/' + name, 'retired name source')
                self.bind_source(self.runtime, 'runtime-text-binding')
                self.refused('retired native runtime mirror in source binding', source=True)
                retired.unlink()
                cfg_path.write_bytes(original_cfg)
                continue
            cfg = json.loads(original_cfg)
            del cfg['files'][staged]
            json_put(self.project, 'config/runtime-text-binding.json', cfg)
            with self.subTest(staged=staged):
                self.refused('source file inventory drift', source=True)
            cfg_path.write_bytes(original_cfg)
        # The complete current snapshot binds committed and modified files alike.
        self.git(self.runtime, 'add', *(port.runtime_native_path(n) for n in port.NAME_NATIVE_FILES
                                         if port.runtime_native_path(n) != 'native/' + n))
        self.git(self.runtime, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'tracked names')
        self.bind_source(self.runtime, 'runtime-text-binding')
        result = self.call('--check', source=True)
        for name in port.NAME_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            if staged == public:
                self.assertEqual(result['provenance']['canonical_native_sources'][public],
                                 port.digest(self.project / public))
            else:
                self.assertEqual(result['provenance']['runtime_source']['source_files'][staged],
                                 port.digest(self.runtime / staged))

    def test_every_native_producer_is_required_for_player_export(self):
        original = json.loads(json.dumps(self.native_receipt))
        for mode, _ in port.build_helper().NATIVE_TRANSFORMS:
            self.native_receipt = json.loads(json.dumps(original))
            self.native_receipt.pop(mode + '_hooks')
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(producer=mode):
                self.refused('native PC profile requires producer: ' + mode)
        self.native_receipt = original
        json_put(self.nb, 'build-receipt.json', original)
        result = self.call('--check')
        self.assertEqual(set(result['provenance']['native_pipeline']),
                         {mode for mode, _ in port.build_helper().NATIVE_TRANSFORMS})

    def test_name_hooks_bind_exact_script_and_sha_string_module_inventory(self):
        self.name_sources(hooks=True)
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        original = json.loads(json.dumps(self.native_receipt['name_text_hooks']))
        script = self.project / 'tools/instrument_name_text_units.py'
        data = script.read_bytes()
        script.write_bytes(data + b'changed instrumenter')
        self.refused('tools/instrument_name_text_units.py content/receipt drift')
        script.unlink()
        self.refused('texture-label source missing/symlink')
        script.write_bytes(data)
        mutations = [(lambda h: h['script'].update(path='/history/instrument_ui_text_units.py'), 'build source path mismatch'),
                     (lambda h: h.pop('script'), 'missing build source binding'),
                     (lambda h: h.pop('staged_module_sources'), 'staged_module_sources inventory mismatch'),
                     (lambda h: h['staged_module_sources'].update({'runtime/src/unrelated.cpp': 'a' * 64}), 'staged_module_sources inventory mismatch')]
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            mutations.extend([
                (lambda h, s=staged: h['staged_module_sources'].pop(s), 'staged_module_sources inventory mismatch'),
                (lambda h, s=staged: h['staged_module_sources'].update({s: '0' * 64}), 'canonical/runtime source binding mismatch'),
                (lambda h, s=staged: h['staged_module_sources'].update({s: port.binding(
                    (self.project if s.startswith('native/') else self.runtime) / s)}), 'canonical/runtime source binding mismatch')])
        for mutate, error in mutations:
            hooks = json.loads(json.dumps(original))
            mutate(hooks)
            self.native_receipt['name_text_hooks'] = hooks
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(hooks=hooks):
                self.refused(error)

    def test_name_enabled_producer_requires_text_ui_metadata_and_actual_module_pair(self):
        self.name_sources(hooks=True)
        for key in ('text_hooks', 'ui_text_hooks'):
            record = self.native_receipt.pop(key)
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(key=key):
                self.refused('native PC profile requires producer')
            self.native_receipt[key] = record
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        for name in port.NAME_NATIVE_FILES:
            (self.project / 'native' / name).unlink()
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                (self.runtime / staged).unlink()
        self.native_receipt['runtime_source'] = self.bind_source(self.runtime, 'runtime-text-binding')
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.refused('missing regular input')

    def test_name_source_export_and_verify_require_instrumenter_dependency_closure(self):
        self.name_sources()
        self.call(source=True)
        for name in port.NAME_SOURCE_TOOLS:
            with self.subTest(archive_missing=name):
                replacement = self.rewrite_archive({name: None})
                expected = ('campaign SOURCE requires' if name in port.CAMPAIGN_SOURCE_FILES else
                            'required archive inventory missing|archive complete runtime source inventory mismatch')
                with self.assertRaisesRegex(ValueError, expected):
                    port.verify_archive(replacement)
        self.destination.unlink()
        for name in port.NAME_SOURCE_TOOLS:
            path = self.project / name
            original = path.read_bytes()
            path.unlink()
            with self.subTest(export_missing=name):
                self.refused('texture-label source missing/symlink', source=True)
            path.write_bytes(original)

    def test_name_source_archive_relocated_real_instrumenter_import_closure(self):
        self.name_sources()
        # Current names snapshot lazily authenticates the native UI list; stage
        # the real transitive UI/profile inputs, not only the old CLI imports.
        closure = port.name_source_tools(lambda name: (PROJECT/name).read_bytes())
        modules = tuple(name for name in closure if name.endswith('.py'))
        for name in closure:
            put(self.project, name, (PROJECT / name).read_bytes())
        for name in port.NAME_NATIVE_FILES:
            data = (PROJECT / 'native' / name).read_bytes()
            put(self.project, 'native/' + name, data)
            staged = port.runtime_native_path(name)
            if staged != 'native/' + name:
                put(self.runtime, staged, data)
        self.bind_source(self.runtime, 'runtime-text-binding')
        self.call(source=True)
        port.verify_archive(self.destination)
        relocated = self.root / 'relocated SOURCE with spaces'
        with zipfile.ZipFile(self.destination) as archive:
            archive.extractall(relocated)
        # Isolated Python and absolute module origins prevent silently borrowing
        # missing imports from the live project's tools or an inherited PYTHONPATH.
        check = """import importlib, pathlib, sys
root = pathlib.Path(sys.argv[1]).resolve()
sys.path.insert(0, str(root / 'tools'))
for relative in sys.argv[2:]:
    module = importlib.import_module(pathlib.Path(relative).stem)
    assert pathlib.Path(module.__file__).resolve() == root / relative, module.__file__
module = importlib.import_module('instrument_name_text_units')
ui = importlib.import_module('instrument_ui_text_units')
assert ui.active_profile().profile_sha256
sys.argv = [str(root / 'tools/instrument_name_text_units.py'), '--help']
module.main()
"""
        result = subprocess.run([sys.executable, '-I', '-B', '-c', check, str(relocated), *modules],
                                cwd=relocated, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('{snapshot,apply}', result.stdout)

    def test_name_source_archive_missing_or_rehashed_tampered_mirrors_refused(self):
        self.name_sources()
        self.call(source=True)
        for name in port.NAME_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            for member in ((public,) if public == staged else (public, 'upstream/runtime/' + staged)):
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'tampered but rehashed'})
                    with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                        port.verify_archive(replacement)
        for side in ('native/', 'upstream/runtime/'):
            members = {side + (n if side == 'native/' else port.runtime_native_path(n)): None
                       for n in port.NAME_NATIVE_FILES
                       if side == 'native/' or port.runtime_native_path(n) != 'native/' + n}
            with self.subTest(missing_side=side):
                replacement = self.rewrite_archive(members)
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing|archive complete runtime source inventory mismatch'):
                    port.verify_archive(replacement)
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            public = 'native/' + name
            mutations = [lambda m, p=public: m['provenance']['canonical_native_sources'].pop(p)]
            if public != staged:
                mutations.append(lambda m, s=staged: m['provenance']['runtime_source']['source_files'].pop(s))
            for mutate in mutations:
                replacement = self.rewrite_archive({}, mutate)
                with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                    port.verify_archive(replacement)
            changes = {public: b'canonical source tampered'}
            if public != staged:
                changes['upstream/runtime/' + staged] = b'both mirrors tampered'
            replacement = self.rewrite_archive(changes)
            with self.assertRaisesRegex(ValueError, '(?:canonical|direct) native source binding mismatch|archive complete runtime source (?:inventory|binding) mismatch|archive complete native source inventory mismatch|complete source-tree'):
                port.verify_archive(replacement)

    def test_name_player_archive_verifies_normalized_hook_evidence(self):
        self.name_sources(hooks=True)
        self.call()
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            mutations = [
                (lambda m, s=staged: m['provenance']['name_text_hooks']['staged_module_sources'].pop(s), 'staged_module_sources inventory mismatch'),
                (lambda m, s=staged: m['provenance']['name_text_hooks']['staged_module_sources'].update({s: '0' * 64}), 'canonical/runtime source binding mismatch'),
                (lambda m, p='native/' + name: m['provenance']['canonical_native_sources'].pop(p), 'archive complete native source inventory mismatch')]
            if staged != 'native/' + name:
                mutations.append((lambda m, s=staged: m['provenance']['runtime_source']['source_files'].pop(s),
                                  'complete source-tree/modified-file disagreement'))
            for mutate, error in mutations:
                with self.subTest(name=name, error=error):
                    replacement = self.rewrite_archive({}, mutate)
                    with self.assertRaisesRegex(ValueError, error):
                        port.verify_archive(replacement)
        replacement = self.rewrite_archive({}, lambda m: m['provenance']['name_text_hooks']['script'].update(sha256='invalid'))
        with self.assertRaisesRegex(ValueError, 'archive native producer provenance mismatch: name_text'):
            port.verify_archive(replacement)

    def direct_source_args(self):
        return port.parser().parse_args(['--source-only', '--project', str(self.project),
            '--runtime-source', str(self.runtime),
            '--runtime-binding', str(self.project / 'config/runtime-text-binding.json'),
            '--destination', str(self.destination)])

    def direct_ru_player_args(self):
        args = self.direct_source_args()
        args.player, args.source_only = True, False
        for key, value in (('runtime_build', self.nb),
                           ('mingw_root', self.mingw), ('sdl_root', self.sdl), ('wgpu_notices', self.notices)):
            setattr(args, key, value)
        for (key, *_), path in zip(port.RU_PACKAGES, self.ru_inputs):
            setattr(args, key, path)
        return args

    def test_ru_payload_changed_after_zip_is_refused_and_temp_removed(self):
        args = self.direct_ru_player_args()
        actual_verify = port.verify_archive
        before = set(Path(os.environ['AGENT_OUT_DIR']).glob('*.zip'))
        for source in self.ru_inputs:
            original = source.read_bytes()
            def change_after_real_verify(path):
                result = actual_verify(path)
                source.write_bytes(original + b'changed after ZIP verification')
                return result
            with self.subTest(source=source.name), mock.patch.object(port, 'verify_archive', side_effect=change_after_real_verify):
                with self.assertRaisesRegex(ValueError, 'changed during export'):
                    port.export(args)
                self.assertFalse(self.destination.exists())
                self.assertEqual(set(Path(os.environ['AGENT_OUT_DIR']).glob('*.zip')), before)
            source.write_bytes(original)

    def test_source_changed_after_zip_is_refused_and_temp_removed(self):
        args = self.direct_source_args()
        actual_verify = port.verify_archive
        before = set(Path(os.environ['AGENT_OUT_DIR']).glob('*.zip'))
        def change_after_real_verify(path):
            result = actual_verify(path)
            put(self.project, 'tools/package_port.py', '# changed after snapshot')
            return result
        with mock.patch.object(port, 'verify_archive', side_effect=change_after_real_verify):
            with self.assertRaisesRegex(ValueError, 'changed during export'):
                port.export(args)
        self.assertFalse(self.destination.exists())
        self.assertEqual(set(Path(os.environ['AGENT_OUT_DIR']).glob('*.zip')), before)

    def test_destination_created_between_check_and_publish_is_preserved(self):
        args = self.direct_source_args()
        actual_verify = port.verify_archive
        def concurrent_create(path):
            result = actual_verify(path)
            self.destination.write_bytes(b'concurrent owner sentinel')
            return result
        with mock.patch.object(port, 'verify_archive', side_effect=concurrent_create):
            with self.assertRaises(FileExistsError):
                port.export(args)
        self.assertEqual(self.destination.read_bytes(), b'concurrent owner sentinel')

    def test_verified_zip_is_published_without_copy_on_the_same_volume(self):
        args = self.direct_source_args()
        actual_verify = port.verify_archive
        observed = {}
        def verified(path):
            observed['file'] = path
            observed['stat'] = path.stat()
            return actual_verify(path)
        with mock.patch.object(port, 'verify_archive', side_effect=verified):
            result = port.export(args)
        final = self.destination.stat()
        self.assertEqual((final.st_dev, final.st_ino), (observed['stat'].st_dev, observed['stat'].st_ino))
        self.assertEqual(result['publication'], 'same-inode')
        self.assertFalse(observed['file'].exists())
        self.assertEqual(actual_verify(self.destination)['sha256'], result['sha256'])

    def test_verified_zip_publishes_without_copy_if_hardlinks_are_unavailable(self):
        if not (sys.platform.startswith('linux') or os.name == 'nt'):
            self.skipTest('exclusive rename implemented for Linux and Windows')
        with mock.patch.object(port.os, 'link', side_effect=OSError(errno.EOPNOTSUPP, 'no links')):
            result = port.export(self.direct_source_args())
        self.assertEqual(result['publication'], 'exclusive-rename')
        self.assertEqual(port.verify_archive(self.destination)['sha256'], result['sha256'])

    def test_zip_staging_uses_destination_volume_when_different(self):
        a, b = Path('/scratch'), Path('/output')
        with mock.patch.object(Path, 'stat', autospec=True,
                               side_effect=lambda path: mock.Mock(st_dev=1 if path == a else 2)):
            self.assertEqual(port._zip_work_dir(a, b / 'PLAYER.zip'), b)

    def test_safe_member_windows_aliases(self):
        for name in ['../x', '/x', 'C:/x', 'C:x', 'a\\b', 'a//b', 'a/./b', 'a/../b', 'a.', 'x/NUL.txt', 'x:y', 'a\x00b']:
            with self.subTest(name=name), self.assertRaises(ValueError):
                port.safe_name(name)


if __name__ == '__main__':
    unittest.main(verbosity=2)
