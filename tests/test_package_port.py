#!/usr/bin/env python3
"""Real exporter seam, tiny invented files/PE images/Git repos; never runs a game."""
from __future__ import annotations

import configparser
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
    'native/at1_hd_textures.hpp': 'runtime/src/gs/gpu/at1_hd_textures.hpp',
    'native/at1_hd_textures.cpp': 'runtime/src/gs/gpu/at1_hd_textures.cpp',
    'native/at1_hd_gpu.inc': 'runtime/src/gs/gpu/at1_hd_gpu.inc',
    'native/at1_hd_xxhash.h': 'runtime/src/gs/gpu/at1_hd_xxhash.h',
    'native/at1_dds.hpp': 'runtime/src/gs/gpu/at1_dds.hpp',
    'native/at1_dds_file.hpp': 'runtime/src/gs/gpu/at1_dds_file.hpp',
    'src/pcsx2_replacement_key.hpp': 'runtime/src/gs/gpu/pcsx2_replacement_key.hpp',
    'native/at1_hd_replacement_stream.hpp': 'runtime/src/gs/gpu/replacement_stream.hpp',
}
HD_SAMPLING = 'native/at1_hd_sampling.wgsl'
HD_SHADER = 'runtime/src/gs/gpu/gs.wgsl'
HD_NOTICE = 'licenses/runtime/xxhash-LICENSE.txt'


def put(root, name, data):
    path = root / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data.encode() if isinstance(data, str) else data)
    return path


def json_put(root, name, data):
    return put(root, name, json.dumps(data, indent=2) + '\n')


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
        self.project.mkdir()
        for name in port.READER_FILES:
            put(self.project, name, 'reader\n')
        put(self.project, 'config/launcher-defaults.ini', '[launcher]\ntextures=\nlanguage=japanese\ntext_package=\nui_text_package=\nprofile=desktop-fhd\nuser_data=user-data\n')
        for name in ['tools/package_port.py', 'tools/build_windows.py', 'tools/instrument_text_units.py',
                     'native/port_launcher.cpp']:
            put(self.project, name, 'original owned source\n')
        profiles = []
        for font, license_name in [(port.FONT_FILES[1], port.FONT_FILES[2]), (port.FONT_FILES[4], port.FONT_FILES[5])]:
            fp = put(self.project, font, 'invented font fixture ' + font)
            lp = put(self.project, license_name, 'invented OFL fixture')
            profiles.append({'file': font, 'sha256': port.digest(fp), 'license_file': license_name, 'license_sha256': port.digest(lp)})
        put(self.project, port.FONT_FILES[3], 'invented font notice')
        json_put(self.project, 'assets/fonts/profiles.json', {'path_base': 'project_root', 'profiles': profiles})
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
            put(self.project, 'native/' + name, 'invented native ' + name)
            put(self.runtime, port.runtime_native_path(name), 'invented native ' + name)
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
        self.ru_inputs = []
        for key, name, magic, _ in port.RU_PACKAGES:
            # These fixtures prove ZIP mechanics only, not package semantics.
            self.ru_inputs.append(put(self.root, 'private RU inputs/' + Path(name).name, magic + b'invented source/translation'))

    def git(self, root, *args):
        return subprocess.check_output(['git', '-c', 'init.defaultBranch=fixture', '-C', str(root), *args], stderr=subprocess.PIPE)

    def bind_source(self, root, label):
        revision = self.git(root, 'rev-parse', 'HEAD').decode().strip()
        changed = set(self.git(root, 'diff', '--name-only', '-z', 'HEAD').decode().split('\0')) - {''}
        changed |= set(self.git(root, 'ls-files', '--others', '--exclude-standard', '-z').decode().split('\0')) - {''}
        diff = self.git(root, 'diff', '--binary', 'HEAD')
        patch = put(self.project, 'patches/' + label + '.patch', diff)
        cfg = {'base_revision': revision, 'files': {n: port.digest(root / n) for n in sorted(changed)},
               'diff_sha256': hashlib.sha256(diff).hexdigest(),
               'patches': [{'path': 'patches/' + label + '.patch', 'sha256': port.digest(patch)}]}
        json_put(self.project, 'config/' + label + '.json', cfg)
        return {'revision': revision, 'modified_files': cfg['files'], 'diff_sha256': cfg['diff_sha256'], 'patches': cfg['patches']}

    def rebind_runtime_receipt(self):
        """Refresh Git/source evidence, never silently refresh feature stamps."""
        self.runtime_identity = self.bind_source(self.runtime, 'runtime-text-binding')
        self.native_receipt['runtime_revision'] = self.runtime_identity['revision']
        self.native_receipt['runtime_source'] = self.runtime_identity
        json_put(self.nb, 'build-receipt.json', self.native_receipt)

    def hd_stamp(self):
        return {'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-wgpu',
                'source_files': {name: port.digest(self.project / name)
                                 for name in (*HD_SOURCES, HD_SAMPLING)}}

    def hd_sources(self):
        """Real public HD code; invented consumer/Git/PE/receipt, no game data."""
        for public, staged in HD_SOURCES.items():
            data = (PROJECT / public).read_bytes()
            put(self.project, public, data)
            put(self.runtime, staged, data)
        code = (PROJECT / HD_SAMPLING).read_bytes()
        put(self.project, HD_SAMPLING, code)
        put(self.runtime, HD_SHADER, b'// invented base shader\n' + code + b'\n')
        put(self.runtime, 'CMakeLists.txt', 'add_library(runtime runtime/src/gs/gpu/at1_hd_textures.cpp)\n')
        self.native_receipt['native_hd'] = self.hd_stamp()
        self.rebind_runtime_receipt()

    def call(self, *extra, source=False, success=True):
        command = [sys.executable, '-B', str(PROJECT / 'tools/package_port.py'), '--source-only' if source else '--player',
                   '--project', str(self.project), '--runtime-source', str(self.runtime),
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
            self.assertTrue({*port.RUNTIME_FILES, 'ArTonelicoLauncher.exe', *port.FONT_FILES, 'NOTICES.md'} <= names)
            self.assertNotIn('gs/pcsx2gs.pdb', names)
            self.assertFalse(any(Path(n).suffix.lower() in {'.at1ru', '.at1ui'} for n in names))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['dependencies']['ArTonelico.exe']['resolutions']['imports:sdl2.dll'], 'SDL2.dll')
            self.assertIn('DX12-only', manifest['dependencies']['gs/pcsx2gs.dll']['resolutions']['delay_imports:dxcompiler.dll'])
            self.assertNotIn('/historical/', archive.read('package-manifest.json').decode())
        verified = subprocess.run([sys.executable, '-B', str(PROJECT / 'tools/package_port.py'), '--verify', str(self.destination)], capture_output=True, text=True)
        self.assertEqual(verified.returncode, 0, verified.stdout + verified.stderr)
        self.assertEqual(json.loads(verified.stdout)['sha256'], result['sha256'])

    def test_new_desktop_script_bindings_cannot_drift(self):
        for mode in ('dialogue_pointer', 'recipe_pointer', 'ui_text'):
            with self.subTest(mode=mode):
                path = put(self.project, 'tools/instrument_' + mode + '_units.py', 'original adapter\n')
                self.native_receipt[mode + '_hooks'] = {'script': {'path': '/history/' + path.name, **port.binding(path)}}
                json_put(self.nb, 'build-receipt.json', self.native_receipt)
                path.write_text('changed adapter\n')
                self.refused(path.name)
                del self.native_receipt[mode + '_hooks']

    def test_desktop_canonical_module_drift_refused_for_source_export(self):
        for ext, sub in (('.hpp', 'include'), ('.cpp', 'src')):
            put(self.project, 'native/at1_desktop_pointer' + ext, 'reviewed adapter\n')
            put(self.runtime, 'runtime/' + sub + '/at1_desktop_pointer' + ext, 'reviewed adapter\n')
        self.bind_source(self.runtime, 'runtime-text-binding')
        (self.project/'native/at1_desktop_pointer.cpp').write_text('changed canonical adapter\n')
        self.refused('canonical native/runtime source mismatch', source=True)

    def test_missing_root_launcher_refused(self):
        (self.lb / 'ArTonelicoLauncher.exe').unlink()
        self.refused('ArTonelicoLauncher.exe')

    def test_tampered_font_refused(self):
        put(self.project, port.FONT_FILES[1], b'tampered')
        self.refused('font/license profile content drift')

    def test_missing_font_notice_refused(self):
        (self.project / port.FONT_FILES[3]).unlink()
        self.refused('NOTICE.txt')

    def test_runtime_source_mismatch_refused(self):
        put(self.runtime, 'CMakeLists.txt', '# source changed after build')
        self.refused('source binding content drift')

    def test_launcher_source_mismatch_refused(self):
        put(self.project, 'native/port_launcher.cpp', '// source changed after launcher build')
        self.refused('launcher source binding drift')

    def test_project_native_and_runtime_mirror_drift_refused(self):
        put(self.project, 'native/at1_text_bootstrap.cpp', '// canonical copy changed')
        self.refused('canonical native/runtime source mismatch')

    def test_stale_receipt_with_new_valid_source_binding_refused(self):
        put(self.runtime, 'CMakeLists.txt', '# correctly rebound source, but old binary')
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
                name = 'tools/instrument_' + mode + '_units.py'
                source = put(self.project, name, 'bound transform source\n')
                self.native_receipt[mode + '_hooks'] = {'script': {'path': '/historical/' + source.name, **port.binding(source)}}
                json_put(self.nb, 'build-receipt.json', self.native_receipt)
                put(self.project, name, 'changed transform source\n')
                self.refused(name + ' content/receipt drift')
                del self.native_receipt[mode + '_hooks']

    def test_missing_required_gs_resource_even_if_receipt_rewritten_refused(self):
        name = GS_RESOURCES[-1]
        (self.gb / name).unlink()
        del self.gs_receipt['payload'][name]
        json_put(self.gb, 'build-receipt.json', self.gs_receipt)
        self.refused('required payload inventory mismatch')

    def test_extra_gs_resource_not_bound_refused(self):
        put(self.gb, 'resources/shaders/unbound.fx', b'unbound')
        self.refused('GS resource inventory drift')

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
        self.refused('unsafe relative path', source=True)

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
            self.assertIn('upstream/runtime/runtime/src/at1_text_bootstrap.cpp', names)
            for name in port.RU_NATIVE_FILES:
                self.assertIn('native/' + name, names)
                self.assertIn('upstream/runtime/' + port.runtime_native_path(name), names)
            self.assertIn('localization/RU_OPENING.md', names)
            self.assertIn(b'separately supplied translation kit', archive.read('SOURCE-BUILD.md'))
            self.assertIn('upstream/gs/' + GS_ROOT + 'pcsx2-gs/compat/Bridge.cpp', names)
            self.assertNotIn('localization/workbook.json', names)
            self.assertFalse(any(Path(n).suffix in port.FORBIDDEN_SUFFIXES for n in names))
            self.assertFalse(any('/shadercache/' in n or n.startswith('private/') for n in names))
            self.assertEqual([n for n in names if n.startswith('localization/')], ['localization/RU_OPENING.md'])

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
                changed.writestr(info, b'tampered' if info.filename == port.FONT_FILES[1] else original.read(info))
        with self.assertRaisesRegex(ValueError, 'archive content hash mismatch'):
            port.verify_archive(replacement)

    def test_archive_missing_root_launcher_even_if_manifest_rewritten_refused(self):
        self.call()
        replacement = self.root / 'missing.zip'
        with zipfile.ZipFile(self.destination) as original, zipfile.ZipFile(replacement, 'w') as changed:
            for info in original.infolist():
                if info.filename == 'ArTonelicoLauncher.exe':
                    continue
                data = original.read(info)
                if info.filename == 'package-manifest.json':
                    manifest = json.loads(data)
                    del manifest['files']['ArTonelicoLauncher.exe']
                    data = json.dumps(manifest).encode()
                changed.writestr(info, data)
        with self.assertRaisesRegex(ValueError, 'required archive inventory missing'):
            port.verify_archive(replacement)

    def test_personalized_ini_is_archive_only_and_paths_are_not_read_or_copied(self):
        textures = 'Z:\\не существует\\SLUS-21445\\replacements'
        original = (self.project / 'config/launcher-defaults.ini').read_bytes()
        self.assertIn('native HD textures require a native HD runtime', self.call('--textures', textures, success=False)['error'])
        self.hd_sources()
        result = self.call('--textures', textures)
        self.assertEqual((self.project / 'config/launcher-defaults.ini').read_bytes(), original)
        with zipfile.ZipFile(self.destination) as archive:
            data = archive.read('config/launcher-defaults.ini')
            self.assertNotIn(b'iso=', data)
            self.assertIn(('textures=' + textures + '\n').encode(), data)
            self.assertIn(b'renderer=native\n', data)
            self.assertFalse(any(Path(n).suffix.lower() == '.iso' or 'SLUS-21445' in n for n in archive.namelist()))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['files']['config/launcher-defaults.ini']['sha256'], hashlib.sha256(data).hexdigest())
            self.assertEqual(result['provenance']['personalized_ini_keys'], ['textures', 'renderer'])

    def test_personalized_native_hd_does_not_select_external_gs(self):
        self.hd_sources()
        texture = put(self.root, 'private HD pack/SLUS-21445/replacements/do-not-copy.png', b'invented private HD pixels')
        textures = str(texture.parent)
        original = (self.project / 'config/launcher-defaults.ini').read_bytes()
        pack_before = {p.relative_to(texture.parent).as_posix(): p.read_bytes()
                       for p in texture.parent.rglob('*') if p.is_file()}
        result = self.call('--textures', textures, '--renderer', 'native')
        self.assertEqual((self.project / 'config/launcher-defaults.ini').read_bytes(), original)
        self.assertEqual(result['provenance']['native_hd'], self.hd_stamp())
        self.assertEqual(result['provenance']['producer_receipts']['runtime'], port.binding(self.nb / 'build-receipt.json'))
        with zipfile.ZipFile(self.destination) as archive:
            data = archive.read('config/launcher-defaults.ini')
            ini = configparser.ConfigParser(interpolation=None)
            ini.read_string(data.decode())
            self.assertEqual(ini['launcher']['renderer'], 'native')
            self.assertEqual(ini['launcher']['textures'], textures)
            self.assertNotIn(b'renderer=pcsx2', data)
            self.assertFalse(any('SLUS-21445' in n or n.endswith('.png') for n in archive.namelist()))
            self.assertFalse(any(n.startswith(('native/', 'src/', 'upstream/')) for n in archive.namelist()))
            self.assertIn(b'BSD 2-Clause License', archive.read(HD_NOTICE))
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['files']['config/launcher-defaults.ini']['sha256'], hashlib.sha256(data).hexdigest())
        self.assertEqual({p.relative_to(texture.parent).as_posix(): p.read_bytes()
                          for p in texture.parent.rglob('*') if p.is_file()}, pack_before)
        self.assertEqual(result['provenance']['personalized_ini_keys'], ['textures', 'renderer'])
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
        bound = result['provenance']['runtime_source']['modified_files']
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
            self.assertEqual(archive.read('upstream/runtime/' + HD_SHADER).count(fragment.strip()), 1)
            self.assertIn(b'runtime/src/gs/gpu/at1_hd_textures.cpp', archive.read('upstream/runtime/CMakeLists.txt'))
            header = archive.read('native/at1_hd_xxhash.h')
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
        for member in members:
            with self.subTest(member=member):
                # Includes the former accepted omissions: canonical replacement
                # stream and staged textures.cpp, with honest ZIP membership.
                replacement = self.rewrite_archive({member: None})
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing') as caught:
                    port.verify_archive(replacement)
                self.assertIn(member, str(caught.exception))

    def test_native_hd_archive_requires_xxhash_notice_even_if_manifest_rewritten(self):
        self.hd_sources()
        for source in (True, False):
            with self.subTest(kind='source' if source else 'player'):
                self.call(source=source)
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                replacement = self.rewrite_archive({HD_NOTICE: None})
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing') as caught:
                    port.verify_archive(replacement)
                self.assertIn(HD_NOTICE, str(caught.exception))
                self.destination.unlink()

    def test_native_hd_player_archive_requires_exact_producer_provenance(self):
        self.hd_sources()
        self.call()
        self.assertEqual(port.verify_archive(self.destination)['provenance']['native_hd'], self.hd_stamp())
        mutations = (
            ('missing', lambda p: p.pop('native_hd')),
            ('incomplete inventory', lambda p: p['native_hd']['source_files'].pop('src/pcsx2_replacement_key.hpp')),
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
            ('native/at1_hd_replacement_stream.hpp', b'// rehashed changed canonical stream\n',
             'archive native HD source binding mismatch'),
            ('upstream/runtime/' + HD_SOURCES['native/at1_hd_textures.cpp'], b'// rehashed changed staged textures\n',
             'archive native HD source binding mismatch'),
            (HD_SAMPLING, fragment + b'\n// rehashed changed canonical sampler\n',
             'archive native HD sampling binding mismatch'),
            ('upstream/runtime/' + HD_SHADER, b'// no embedded HD sampler\n',
             'archive native HD embedded sampler mismatch'),
            ('upstream/runtime/' + HD_SHADER, fragment + b'\n' + fragment,
             'archive native HD embedded sampler mismatch'),
            ('upstream/runtime/CMakeLists.txt', b'# HD module not consumed\n',
             'archive native HD CMake consumer missing'),
        )
        for member, data, error in cases:
            with self.subTest(member=member, error=error):
                replacement = self.rewrite_archive({member: data})
                with self.assertRaisesRegex(ValueError, error):
                    port.verify_archive(replacement)

    def test_legacy_no_hd_exports_remain_valid_but_cannot_request_native_textures(self):
        result = self.call('--textures', 'Z:/not present/replacements', '--renderer', 'native', success=False)
        self.assertIn('native HD textures require a native HD runtime', result['error'])
        self.assertFalse(self.destination.exists())
        for source, extra in ((False, ()), (False, ('--renderer', 'native')), (True, ())):
            with self.subTest(source=source, extra=extra):
                result = self.call(*extra, source=source)
                self.assertNotIn('native_hd', result['provenance'])
                self.assertFalse(set(HD_SOURCES) & set(result['provenance']['canonical_native_sources']))
                with zipfile.ZipFile(self.destination) as archive:
                    self.assertNotIn(HD_NOTICE, archive.namelist())
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                self.destination.unlink()

    def test_native_hd_missing_or_tampered_modules_refused_with_honest_source_bindings(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        cases = (
            (self.project, 'native/at1_hd_replacement_stream.hpp', None, 'missing regular input'),
            (self.project, 'src/pcsx2_replacement_key.hpp', b'// changed key\n', 'canonical native/runtime source binding mismatch'),
            (self.runtime, HD_SOURCES['native/at1_hd_gpu.inc'], None, 'missing regular input'),
            (self.runtime, HD_SOURCES['native/at1_hd_textures.cpp'], b'// changed staged module\n', 'canonical native/runtime source binding mismatch'),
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

    def test_native_hd_binding_omission_and_honest_tracked_unbound_source_refused(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        staged = HD_SOURCES['native/at1_hd_replacement_stream.hpp']
        cfg_path = self.project / 'config/runtime-text-binding.json'
        original = cfg_path.read_bytes()
        cfg = json.loads(original)
        del cfg['files'][staged]
        json_put(self.project, 'config/runtime-text-binding.json', cfg)
        self.refused('source binding path/diff drift', source=True)
        cfg_path.write_bytes(original)
        self.git(self.runtime, 'add', staged)
        self.git(self.runtime, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'tracked HD stream')
        self.rebind_runtime_receipt()
        self.refused('canonical native/runtime source binding mismatch: ' + staged, source=True)

    def test_native_hd_player_requires_exact_current_producer_stamp_even_without_personalization(self):
        self.hd_sources()
        self.assertEqual(self.call('--check')['provenance']['native_hd'], self.hd_stamp())
        stamp = self.hd_stamp()
        mutations = (
            ('missing', lambda r: r.pop('native_hd')),
            ('incomplete inventory', lambda r: r['native_hd']['source_files'].pop('src/pcsx2_replacement_key.hpp')),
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
        public = 'native/at1_hd_textures.cpp'
        data = (self.project / public).read_bytes() + b'\n// new reviewed HD source\n'
        put(self.project, public, data)
        put(self.runtime, HD_SOURCES[public], data)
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
            (HD_SHADER, b'// no embedded HD sampler\n', 'canonical native HD sampling/runtime shader mismatch'),
            (HD_SHADER, fragment + b'\n' + fragment, 'canonical native HD sampling/runtime shader mismatch'),
            ('CMakeLists.txt', b'# HD module not consumed\n', 'native HD source absent from runtime CMake consumer'),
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
        public = 'native/at1_hd_xxhash.h'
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
        result=self.call('--renderer','native',source=True,success=False)
        self.assertIn('PLAYER-only',result['error'])
        self.assertFalse(self.destination.exists())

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
                self.refused('canonical native/runtime source mismatch', source=True)
                path.unlink()
                self.refused('missing regular input', source=True)
                path.write_bytes(original)

    def test_ru_missing_staged_module_even_after_source_rebinding_refused(self):
        for name in port.RU_NATIVE_FILES:
            path = self.runtime / port.runtime_native_path(name)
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
            path = self.runtime / staged
            original = path.read_bytes()
            with self.subTest(name=name):
                cfg = json.loads(original_cfg)
                del cfg['files'][staged]
                json_put(self.project, 'config/runtime-text-binding.json', cfg)
                self.refused('source binding path/diff drift', source=True)
                cfg_path.write_bytes(original_cfg)
                path.write_bytes(original + b'tampered staged source')
                self.refused('source binding content drift', source=True)
                path.write_bytes(original)

    def test_legacy_runtime_without_ru_modules_stays_valid_but_cannot_bundle_ru(self):
        for name in port.RU_NATIVE_FILES:
            (self.runtime / port.runtime_native_path(name)).unlink()
        self.bind_source(self.runtime, 'runtime-text-binding')
        self.assertEqual(self.call(source=True)['status'], 'exported')
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        self.destination.unlink()
        result = self.call(*self.ru_flags(), '--check', success=False)
        self.assertIn('missing regular input', result['error'])
        self.assertIn('at1_text_source.hpp', result['error'])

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
                with self.assertRaisesRegex(ValueError, 'non-source archive member'):
                    port.verify_archive(replacement)

    def test_source_archive_requires_full_ru_module_inventory_and_binding(self):
        self.call(source=True)
        for name in port.RU_NATIVE_FILES:
            for member in ('native/' + name, 'upstream/runtime/' + port.runtime_native_path(name)):
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'tampered but rehashed'})
                    with self.assertRaisesRegex(ValueError, 'canonical native source binding mismatch'):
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
        for name in port.NAME_NATIVE_FILES:
            put(self.project, 'native/' + name, 'invented name source ' + name)
            put(self.runtime, port.runtime_native_path(name), 'invented name source ' + name)
        for name in port.NAME_SOURCE_TOOLS:
            if not (self.project / name).exists():
                put(self.project, name, '# invented name dependency ' + name + '\n')
        self.runtime_identity = self.bind_source(self.runtime, 'runtime-text-binding')
        self.native_receipt['runtime_source'] = self.runtime_identity
        if hooks:
            for mode in ('ui_text', 'name_text'):
                script = put(self.project, 'tools/instrument_' + mode + '_units.py', '# invented ' + mode + ' transform\n')
                self.native_receipt[mode + '_hooks'] = {'script': {'path': '/historical/' + script.name, **port.binding(script)}}
            # Complete synthetic UI producer evidence for this exporter seam.
            # The owned unit below is invented; this does not claim AOT/game
            # correctness. Real profile/instruction tests live separately.
            builder = port.build_helper()
            for name in (builder.UI_PROFILE_SOURCE, builder.UI_PROFILE_VALIDATOR):
                put(self.project, name, (PROJECT / name).read_bytes())
            profile = builder.ui_source_profile(self.project)
            generated = self.root / 'invented UI generated'
            unit = put(generated, 'unit_0000.cpp', '// invented exporter UI fixture\n')
            files = {unit.name: port.digest(unit)}
            source_hooks = json.loads((self.project / builder.UI_PROFILE_SOURCE).read_text())['hooks']
            by_group = lambda group: [f"{int(hook['address'], 16):08X}" for hook in source_hooks if hook['group'] == group]
            record = {'format': 'at1-ui-unit-output-v1', 'input': {
                'format': 'at1-ui-unit-input-v2', 'elf_sha256': self.native_receipt['elf_sha256'],
                'profile_id': profile['id'], 'profile_sha256': profile['sha256'], 'files': files},
                'instrumenter_sha256': port.digest(self.project / 'tools/instrument_ui_text_units.py'),
                'source_profile': profile,
                'module_sources': {'native/' + name: port.digest(self.project / ('native/' + name)) for name in
                                   ('at1_ui_text.cpp', 'at1_ui_text.hpp', 'at1_input_prompts.cpp', 'at1_input_prompts.hpp', 'at1_text_layout.hpp')},
                'hooks': {pc: unit.name for pc in by_group('ui')},
                'prompt_hooks': {pc: unit.name for pc in by_group('prompt')},
                'delegated_metrics': by_group('metric'), 'delegated_copies': by_group('copy'), 'files': files}
            receipt = json_put(generated, 'at1-ui-instrumentation.json', record)
            self.native_receipt['generated'] = str(generated)
            self.native_receipt['ui_text_hooks'].update(source_profile=profile, receipt=port.binding(receipt))
            self.native_receipt['ui_source_profile'] = builder.validate_ui_profile_receipt(generated, self.native_receipt, self.project)
            # Match the real producer: runtime path -> SHA256 STRING, not a
            # size/hash file binding (the script above has that other shape).
            self.native_receipt['name_text_hooks']['staged_module_sources'] = {
                port.runtime_native_path(n): port.digest(self.runtime / port.runtime_native_path(n))
                for n in port.NAME_NATIVE_FILES}
        json_put(self.nb, 'build-receipt.json', self.native_receipt)


    def system_sources(self, hooks=False):
        for name in port.SYSTEM_NATIVE_FILES:
            put(self.project, 'native/' + name, 'invented System source ' + name)
            put(self.runtime, port.runtime_native_path(name), 'invented System source ' + name)
        cmake = self.runtime / 'CMakeLists.txt'
        cmake.write_text(cmake.read_text() + '\nadd_library(system runtime/src/at1_system_menu.cpp)\n')
        if hooks:
            self.name_sources(hooks=True)
            generated = Path(self.native_receipt['generated'])
            record = json.loads((generated / 'at1-ui-instrumentation.json').read_text())
            # Synthetic producer evidence tests export ownership only. Actual
            # retail instructions and CPU parity are tested by the native suite.
            record['system_widgets'] = {'unit': 'unit_0000.cpp', 'entry': '002CD860', 'fixture': True}
            record['module_sources'].update({'native/' + n: port.digest(self.project / 'native' / n)
                                             for n in port.SYSTEM_UI_FILES})
            receipt = json_put(generated, 'at1-ui-instrumentation.json', record)
            self.native_receipt['ui_text_hooks'].update(
                receipt=port.binding(receipt),
                staged_module_sources={port.runtime_native_path(Path(n).name): value
                                       for n, value in record['module_sources'].items()})
            self.native_receipt['canonical_native_sources'] = {
                'native/' + n: port.digest(self.project / 'native' / n) for n in port.SYSTEM_NATIVE_FILES}
        self.rebind_runtime_receipt()

    def test_system_pair_is_optional_for_legacy_ru_even_with_new_public_sources(self):
        self.assertEqual(port.SYSTEM_UI_FILES, ('at1_system_menu.hpp', 'at1_system_menu.cpp', 'at1_native_ui.hpp', 'at1_pc_settings_model.hpp'))
        self.assertEqual(port.SYSTEM_NATIVE_FILES, (*port.SYSTEM_UI_FILES, 'at1_native_ui_bridge.hpp'))
        self.assertEqual(port.runtime_native_path('at1_native_ui.hpp'), 'runtime/include/at1_native_ui.hpp')
        self.assertEqual(port.runtime_native_path('at1_native_ui_bridge.hpp'), 'runtime/src/gs/gpu/at1_native_ui_bridge.hpp')
        self.assertFalse(set(port.SYSTEM_NATIVE_FILES) & set(port.RU_NATIVE_FILES))
        for name in port.SYSTEM_NATIVE_FILES:
            put(self.project, 'native/' + name, 'new optional public module ' + name)
        for source in (False, True):
            with self.subTest(source=source):
                result = self.call(source=source)
                self.assertEqual(set(result['provenance']['canonical_native_sources']),
                                 {'native/' + n for n in (*port.TEXT_NATIVE_FILES, *port.RU_NATIVE_FILES)})
                self.assertNotIn('system_menu_hooks', result['provenance'])
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                self.destination.unlink()

    def test_system_staging_without_russian_modules_does_not_claim_an_active_hook(self):
        self.system_sources()
        for name in port.RU_NATIVE_FILES:
            (self.runtime / port.runtime_native_path(name)).unlink()
        self.rebind_runtime_receipt()
        for source in (False, True):
            result = self.call(source=source)
            self.assertEqual(set(result['provenance']['canonical_native_sources']),
                             {'native/' + n for n in (*port.TEXT_NATIVE_FILES, *port.SYSTEM_NATIVE_FILES)})
            self.assertNotIn('system_menu_hooks', result['provenance'])
            self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
            self.destination.unlink()

    def test_system_source_and_player_export_bind_the_pair_and_ui_ownership(self):
        self.system_sources(hooks=True)
        source = self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name in port.SYSTEM_NATIVE_FILES:
                public, staged = 'native/' + name, port.runtime_native_path(name)
                self.assertEqual(archive.read(public), archive.read('upstream/runtime/' + staged))
                self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                 source['provenance']['runtime_source']['modified_files'][staged])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
        self.destination.unlink()
        player = self.call()
        expected = {port.runtime_native_path(n): port.digest(self.runtime / port.runtime_native_path(n))
                    for n in port.SYSTEM_UI_FILES}
        self.assertEqual(player['provenance']['system_menu_hooks'], {'staged_module_sources': expected})
        with zipfile.ZipFile(self.destination) as archive:
            record = json.loads(archive.read('diagnostics/build/at1-ui-instrumentation.json'))
        self.assertEqual(set(record['module_sources']), {'native/' + n for n in (
            'at1_ui_text.cpp', 'at1_ui_text.hpp', 'at1_input_prompts.cpp', 'at1_input_prompts.hpp', 'at1_text_layout.hpp',
            *port.SYSTEM_UI_FILES)})
        bridge = 'native/at1_native_ui_bridge.hpp'
        self.assertIn(bridge, player['provenance']['canonical_native_sources'])
        self.assertNotIn(bridge, record['module_sources'])
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_system_missing_or_changed_public_and_staged_modules_refuse_export(self):
        self.system_sources(hooks=True)
        for name in port.SYSTEM_NATIVE_FILES:
            for root, relative in ((self.project, 'native/' + name), (self.runtime, port.runtime_native_path(name))):
                path = root / relative
                original = path.read_bytes()
                for source in (False, True):
                    with self.subTest(name=name, root=root.name, source=source):
                        path.unlink()
                        self.refused('missing regular input', source=source)
                        path.write_bytes(original + b'changed')
                        self.refused('canonical native/runtime source mismatch' if root == self.project
                                     else 'source binding content drift', source=source)
                        path.write_bytes(original)

    def test_system_partial_staging_still_requires_pair_after_rebinding(self):
        self.system_sources()
        for name in port.SYSTEM_NATIVE_FILES:
            path = self.runtime / port.runtime_native_path(name)
            original = path.read_bytes()
            path.unlink()
            self.rebind_runtime_receipt()
            for source in (False, True):
                with self.subTest(name=name, source=source):
                    self.refused('missing regular input', source=source)
            path.write_bytes(original)
        self.rebind_runtime_receipt()

    def test_system_runtime_cmake_consumer_is_required_even_after_rebinding(self):
        self.system_sources()
        put(self.runtime, 'CMakeLists.txt', '# staged pair is not compiled\n')
        self.rebind_runtime_receipt()
        for source in (False, True):
            with self.subTest(source=source):
                self.refused('native System source absent from runtime CMake consumer', source=source)

    def test_system_cmake_reference_requires_whole_absent_pair_after_rebinding(self):
        self.system_sources()
        for name in port.SYSTEM_NATIVE_FILES:
            (self.runtime / port.runtime_native_path(name)).unlink()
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
            (self.runtime / port.runtime_native_path(name)).unlink()
        for name in port.SYSTEM_UI_FILES:
            self.native_receipt['ui_text_hooks']['staged_module_sources'].pop(port.runtime_native_path(name))
        put(self.runtime, 'CMakeLists.txt', '# System staging and CMake reference both removed\n')
        self.rebind_runtime_receipt()
        self.refused('System UI canonical/runtime source binding mismatch')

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
                              'System UI canonical producer source mismatch'))
        for mutate, error in mutations:
            changed = json.loads(json.dumps(record))
            self.native_receipt = json.loads(json.dumps(original))
            mutate(changed, self.native_receipt)
            json_put(generated, receipt_path.name, changed)
            self.native_receipt['ui_text_hooks']['receipt'] = port.binding(receipt_path)
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(error=error, producer=self.native_receipt['ui_text_hooks']):
                self.refused(error)

    def test_system_source_archive_rejects_missing_or_rehashed_mirrors_and_bindings(self):
        self.system_sources()
        self.call(source=True)
        for name in port.SYSTEM_NATIVE_FILES:
            public, staged = 'native/' + name, port.runtime_native_path(name)
            for member in (public, 'upstream/runtime/' + staged):
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'changed but rehashed'})
                    with self.assertRaisesRegex(ValueError, 'canonical native source binding mismatch'):
                        port.verify_archive(replacement)
            for mutate in (lambda m, s=staged: m['provenance']['runtime_source']['modified_files'].pop(s),
                           lambda m, p=public: m['provenance']['canonical_native_sources'].pop(p)):
                replacement = self.rewrite_archive({}, mutate)
                with self.assertRaisesRegex(ValueError, 'canonical native source binding mismatch'):
                    port.verify_archive(replacement)
        cmake = b'# complete sources do not compile the System consumer\n'
        replacement = self.rewrite_archive({'upstream/runtime/CMakeLists.txt': cmake},
            lambda m: m['provenance']['runtime_source']['modified_files'].update(
                {'CMakeLists.txt': hashlib.sha256(cmake).hexdigest()}))
        with self.assertRaisesRegex(ValueError, 'archive native System CMake consumer missing'):
            port.verify_archive(replacement)

    def test_system_source_archive_cmake_requires_pair_after_all_module_evidence_is_removed(self):
        self.system_sources()
        self.call(source=True)
        removed = {}
        for name in port.SYSTEM_NATIVE_FILES:
            removed['native/' + name] = None
            removed['upstream/runtime/' + port.runtime_native_path(name)] = None
        def erase_module_evidence(manifest):
            for name in port.SYSTEM_NATIVE_FILES:
                manifest['provenance']['canonical_native_sources'].pop('native/' + name)
                manifest['provenance']['runtime_source']['modified_files'].pop(port.runtime_native_path(name))
        replacement = self.rewrite_archive(removed, erase_module_evidence)
        with self.assertRaisesRegex(ValueError, 'required archive inventory missing: .*at1_system_menu'):
            port.verify_archive(replacement)

    def test_system_player_archive_requires_bound_ui_ownership(self):
        self.system_sources(hooks=True)
        self.call()
        for name in port.SYSTEM_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            mutations = [
                (lambda m, s=staged: m['provenance']['runtime_source']['modified_files'].pop(s),
                 'System UI canonical/runtime source binding mismatch'),
                (lambda m, p='native/' + name: m['provenance']['canonical_native_sources'].pop(p),
                 'System UI canonical/runtime source binding mismatch')]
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
        replacement = self.rewrite_archive({member: json.dumps(record).encode()})
        with self.assertRaisesRegex(ValueError, 'System UI producer module inventory mismatch'):
            port.verify_archive(replacement)

    def test_name_source_and_player_exports_bind_the_optional_pair_and_explicit_hooks(self):
        self.name_sources(hooks=True)
        source = self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            names = set(archive.namelist())
            self.assertTrue(set(port.NAME_SOURCE_TOOLS) <= names)
            for name in port.NAME_NATIVE_FILES:
                public, staged = 'native/' + name, port.runtime_native_path(name)
                self.assertEqual(archive.read(public), archive.read('upstream/runtime/' + staged))
                self.assertEqual(source['provenance']['canonical_native_sources'][public],
                                 source['provenance']['runtime_source']['modified_files'][staged])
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
            for root, relative in ((self.project, 'native/' + name), (self.runtime, port.runtime_native_path(name))):
                path = root / relative
                original = path.read_bytes()
                for source in (False, True):
                    with self.subTest(name=name, root=root.name, source=source):
                        path.unlink()
                        self.refused('missing regular input', source=source)
                        path.write_bytes(original + b'tampered')
                        self.refused('canonical native/runtime source mismatch' if root == self.project
                                     else 'source binding content drift', source=source)
                        path.write_bytes(original)

    def test_name_one_sided_sources_refuse_even_with_fresh_source_binding(self):
        self.name_sources()
        for root, names in ((self.project, ['native/' + n for n in port.NAME_NATIVE_FILES]),
                            (self.runtime, [port.runtime_native_path(n) for n in port.NAME_NATIVE_FILES])):
            originals = {n: (root / n).read_bytes() for n in names}
            for missing in ([n] for n in names):
                with self.subTest(root=root.name, missing=missing):
                    for n in missing:
                        (root / n).unlink()
                    self.bind_source(self.runtime, 'runtime-text-binding')
                    self.refused('missing regular input', source=True)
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

    def test_name_source_binding_omission_or_tracked_unbound_module_refused(self):
        self.name_sources()
        cfg_path = self.project / 'config/runtime-text-binding.json'
        original_cfg = cfg_path.read_bytes()
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            cfg = json.loads(original_cfg)
            del cfg['files'][staged]
            json_put(self.project, 'config/runtime-text-binding.json', cfg)
            with self.subTest(staged=staged):
                self.refused('source binding path/diff drift', source=True)
            cfg_path.write_bytes(original_cfg)
        # Honest source identity, but a module absorbed into HEAD still needs
        # the explicit canonical/runtime hash binding required by this feature.
        self.git(self.runtime, 'add', *(port.runtime_native_path(n) for n in port.NAME_NATIVE_FILES))
        self.git(self.runtime, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'tracked names')
        self.bind_source(self.runtime, 'runtime-text-binding')
        self.refused('canonical native source missing from runtime binding', source=True)

    def test_name_group_is_independent_of_legacy_ru_eight_and_staging_is_not_hook_evidence(self):
        for source in (False, True):
            with self.subTest(legacy_source=source):
                result = self.call(source=source)
                self.assertEqual(set(result['provenance']['canonical_native_sources']),
                                 {'native/' + n for n in (*port.TEXT_NATIVE_FILES, *port.RU_NATIVE_FILES)})
                self.assertNotIn('name_text_hooks', result['provenance'])
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                self.destination.unlink()
        self.name_sources(hooks=False)
        result = self.call()
        self.assertNotIn('name_text_hooks', result['provenance'])
        for name in port.NAME_NATIVE_FILES:
            replacement = self.rewrite_archive({}, lambda m, p='native/' + name:
                                               m['provenance']['canonical_native_sources'].pop(p))
            with self.subTest(staged_without_hooks=name), self.assertRaisesRegex(ValueError, 'canonical/runtime source binding mismatch'):
                port.verify_archive(replacement)
        self.destination.unlink()
        for name in port.RU_NATIVE_FILES:
            (self.runtime / port.runtime_native_path(name)).unlink()
        self.bind_source(self.runtime, 'runtime-text-binding')
        result = self.call(source=True)
        self.assertTrue({'native/' + n for n in port.NAME_NATIVE_FILES} <= set(result['provenance']['canonical_native_sources']))
        self.assertFalse({'native/' + n for n in port.RU_NATIVE_FILES} & set(result['provenance']['canonical_native_sources']))
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])

    def test_name_hooks_bind_exact_script_and_sha_string_module_inventory(self):
        self.name_sources(hooks=True)
        self.assertEqual(self.call('--check')['status'], 'checked-only')
        original = json.loads(json.dumps(self.native_receipt['name_text_hooks']))
        script = self.project / 'tools/instrument_name_text_units.py'
        data = script.read_bytes()
        script.write_bytes(data + b'changed instrumenter')
        self.refused('tools/instrument_name_text_units.py content/receipt drift')
        script.unlink()
        self.refused('missing regular input')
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
                (lambda h, s=staged: h['staged_module_sources'].update({s: port.binding(self.runtime / s)}), 'canonical/runtime source binding mismatch')])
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
                self.refused('requires text_hooks and ui_text_hooks producer metadata')
            self.native_receipt[key] = record
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        for name in port.NAME_NATIVE_FILES:
            (self.project / 'native' / name).unlink()
            (self.runtime / port.runtime_native_path(name)).unlink()
        self.native_receipt['runtime_source'] = self.bind_source(self.runtime, 'runtime-text-binding')
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        self.refused('missing regular input')

    def test_name_source_export_and_verify_require_instrumenter_dependency_closure(self):
        self.name_sources()
        self.call(source=True)
        for name in port.NAME_SOURCE_TOOLS:
            with self.subTest(archive_missing=name):
                replacement = self.rewrite_archive({name: None})
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing'):
                    port.verify_archive(replacement)
        self.destination.unlink()
        for name in port.NAME_SOURCE_TOOLS:
            path = self.project / name
            original = path.read_bytes()
            path.unlink()
            with self.subTest(export_missing=name):
                self.refused('missing regular input', source=True)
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
            put(self.runtime, port.runtime_native_path(name), data)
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
            for member in ('native/' + name, 'upstream/runtime/' + port.runtime_native_path(name)):
                with self.subTest(member=member):
                    replacement = self.rewrite_archive({member: None})
                    with self.assertRaisesRegex(ValueError, 'required archive inventory missing'):
                        port.verify_archive(replacement)
                    replacement = self.rewrite_archive({member: b'tampered but rehashed'})
                    with self.assertRaisesRegex(ValueError, 'canonical native source binding mismatch'):
                        port.verify_archive(replacement)
        for side in ('native/', 'upstream/runtime/'):
            members = {side + (n if side == 'native/' else port.runtime_native_path(n)): None
                       for n in port.NAME_NATIVE_FILES}
            with self.subTest(missing_side=side):
                replacement = self.rewrite_archive(members)
                with self.assertRaisesRegex(ValueError, 'required archive inventory missing'):
                    port.verify_archive(replacement)
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            public = 'native/' + name
            for mutate in (lambda m, s=staged: m['provenance']['runtime_source']['modified_files'].pop(s),
                           lambda m, p=public: m['provenance']['canonical_native_sources'].pop(p)):
                replacement = self.rewrite_archive({}, mutate)
                with self.assertRaisesRegex(ValueError, 'canonical native source binding mismatch'):
                    port.verify_archive(replacement)
            replacement = self.rewrite_archive({public: b'both mirrors tampered',
                                               'upstream/runtime/' + staged: b'both mirrors tampered'})
            with self.assertRaisesRegex(ValueError, 'canonical native source binding mismatch'):
                port.verify_archive(replacement)

    def test_name_player_archive_verifies_normalized_hook_evidence(self):
        self.name_sources(hooks=True)
        self.call()
        for name in port.NAME_NATIVE_FILES:
            staged = port.runtime_native_path(name)
            for mutate, error in (
                (lambda m, s=staged: m['provenance']['name_text_hooks']['staged_module_sources'].pop(s), 'staged_module_sources inventory mismatch'),
                (lambda m, s=staged: m['provenance']['name_text_hooks']['staged_module_sources'].update({s: '0' * 64}), 'canonical/runtime source binding mismatch'),
                (lambda m, s=staged: m['provenance']['runtime_source']['modified_files'].pop(s), 'canonical/runtime source binding mismatch'),
                (lambda m, p='native/' + name: m['provenance']['canonical_native_sources'].pop(p), 'canonical/runtime source binding mismatch')):
                with self.subTest(name=name, error=error):
                    replacement = self.rewrite_archive({}, mutate)
                    with self.assertRaisesRegex(ValueError, error):
                        port.verify_archive(replacement)
        replacement = self.rewrite_archive({}, lambda m: m['provenance']['name_text_hooks']['script'].update(sha256='invalid'))
        with self.assertRaisesRegex(ValueError, 'invalid archive name_text_hooks script binding'):
            port.verify_archive(replacement)

    def direct_source_args(self):
        return port.parser().parse_args(['--source-only', '--project', str(self.project),
            '--runtime-source', str(self.runtime), '--gs-source', str(self.gs),
            '--runtime-binding', str(self.project / 'config/runtime-text-binding.json'),
            '--gs-binding', str(self.project / 'config/gs-portable-source-binding.json'),
            '--destination', str(self.destination)])

    def direct_ru_player_args(self):
        args = self.direct_source_args()
        args.player, args.source_only = True, False
        for key, value in (('runtime_build', self.nb), ('gs_build', self.gb), ('launcher_build', self.lb),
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

    def test_safe_member_windows_aliases(self):
        for name in ['../x', '/x', 'C:/x', 'C:x', 'a\\b', 'a//b', 'a/./b', 'a/../b', 'a.', 'x/NUL.txt', 'x:y', 'a\x00b']:
            with self.subTest(name=name), self.assertRaises(ValueError):
                port.safe_name(name)


if __name__ == '__main__':
    unittest.main(verbosity=2)
