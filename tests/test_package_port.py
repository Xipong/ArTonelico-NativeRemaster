#!/usr/bin/env python3
"""Real exporter seam, tiny invented files/PE images/Git repos; never runs a game."""
from __future__ import annotations

import configparser
import errno
import hashlib
import importlib.util
import io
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

# Fixture staging follows the current producer. Delivery is independently
# exercised by consumers compiled from the relocated SOURCE payload.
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


class InstalledProgramTests(unittest.TestCase):
    def test_program_zip_keeps_the_logical_source_and_checks_every_physical_bank(self):
        # Exercise the importer and archive reader without Linux-only staging
        # or a retail disc. Only the identity pins and output streams change.
        cd = port.component_tools(PROJECT)
        cd.write_new = zipfile.ZipFile.writestr
        cd.synced_output = lambda archive, name: archive.open(name, 'w')
        producers = {name: port.binding(PROJECT / name) for name in (*port.COMPONENT_TOOLS, *port.COMPONENT_READERS)}
        canonical = {name: producers[name]['sha256'] for name in (*port.COMPONENT_READERS, port._NATIVE_SOURCES.PROGRAM_BANK_TOOL, port._NATIVE_SOURCES.MEDIA_TOOL)}

        def sha(data):
            return hashlib.sha256(data).hexdigest()

        for size in (72, 9_974_324):
            elf = (bytes(range(251)) * (size // 251 + 1))[:size]
            tail = bytes(-size % cd.SECTOR)
            disc = elf + tail
            cd.ELF_SHA256, cd.ISO_BYTES, cd.ISO_SHA256 = sha(elf), len(disc), sha(disc)
            plan = [cd.Extent(0, size, 'boot.elf'), cd.Extent(size, len(tail), '_disc/gap-0.bin')]
            layout = (f'AT1LAY01\n{len(disc)}\t{sha(disc)}\n0\t{size}\t{sha(elf)}\tboot.elf\n'
                      f'{size}\t{len(tail)}\t{sha(tail)}\t_disc/gap-0.bin\n').encode()
            cd.SOURCE_INDEX_SHA256 = sha(layout)
            with zipfile.ZipFile(io.BytesIO(), 'w') as stage:
                cd._write_components(stage, plan, lambda at, n: disc[at:at + n])
                files = {path: stage.read(path) for path in stage.namelist()}
            expected = {'system/memory.at1data'} if size == 72 else set(cd.program_image.PATHS)
            self.assertEqual(set(files), expected | {'disc.at1layout', 'manifest.json', '_disc/gap-0.bin'})
            self.assertEqual(files['disc.at1layout'], layout)

            def verify():
                with zipfile.ZipFile(io.BytesIO(), 'w') as archive:
                    bindings = {}
                    for path, body in files.items():
                        member = 'game-data/' + path
                        archive.writestr(member, body)
                        bindings[member] = {'size': len(body), 'sha256': sha(body)}
                    provenance = {'accepted_elf_sha256': sha(elf), 'canonical_native_sources': canonical}
                    record = {'logical_bytes': len(disc), 'producer_sources': producers, 'files': bindings}
                    with mock.patch.object(port, 'component_verifier', return_value=cd):
                        port.verify_component_game_data(archive, {'provenance': provenance}, record, set(bindings))

            verify()
            target = 'system/memory.at1data' if size == 72 else 'database/skills.at1db'
            files[target] = files[target][:-1] + bytes([files[target][-1] ^ 1])
            with self.assertRaisesRegex(ValueError, 'reconstructed boot ELF'):
                verify()  # The attacker also replaced the outer file hashes.


class ExportTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Bind the same Git selected by the caller, without searching a long
        # PATH (including Windows mounts on WSL) for every source inspection.
        git = shutil.which('git')
        if git is None:
            raise FileNotFoundError('package fixtures require Git')
        cls.enterClassContext(mock.patch.dict(os.environ, PATH=str(Path(git).parent) + os.pathsep + os.environ['PATH']))
        # Build and bind the runtime repository and the native profile once.
        # Move them offline: a case must not be able to use a stale receipt path
        # to read or mutate the original generated tree.
        seed = cls()
        cls.addClassCleanup(seed.doCleanups)
        seed.setUp()
        template = seed.root.with_name(seed.root.name + ' template')
        seed.root.rename(template)
        # The seed TemporaryDirectory owns the renamed tree, including read-only Git objects.
        cls._template = template
        cls.addClassCleanup(delattr, cls, '_template')

    def setUp(self):
        workspace = Path(self.enterContext(tempfile.TemporaryDirectory(
            prefix='port seam ', dir=os.environ.get('AGENT_RUN_DIR'))))
        self.enterContext(mock.patch.dict(os.environ, AGENT_RUN_DIR=str(workspace), AGENT_OUT_DIR=str(workspace)))
        self.root = workspace / 'case'
        self.root.mkdir()
        self.project = self.root / 'project'
        self.runtime = self.root / 'runtime source'
        self.nb = self.root / 'native build'
        self.mingw = self.root / 'mingw'
        self.sdl = self.root / 'sdl'
        self.notices = self.root / 'vulkan notices'
        self.destination = self.root / 'new player.zip'
        self.ru_inputs = [self.root / 'private RU inputs' / Path(name).name
                          for _, name, _, _ in port.RU_PACKAGES]
        template = getattr(type(self), '_template', None)
        if template is not None:
            # Independent files (including .git), not hardlinks. Tests modify
            # sources, commit, unlink DLLs, and corrupt receipts in place.
            shutil.copytree(template, self.root, dirs_exist_ok=True)
            self.native_receipt = json.loads((self.nb / 'build-receipt.json').read_bytes())
            self.runtime_identity = self.native_receipt['runtime_source']
            generated = self.root / Path(self.native_receipt['generated']).name
            self.native_receipt['generated'] = str(generated)
            self.native_receipt['native_compilation']['path'] = str(generated / port.COMPILATION_RECEIPT)
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            return
        self.project.mkdir()
        for name in port.READER_FILES:
            put(self.project, name, 'reader\n')
        put(self.project, 'SOURCE-BUILD.md', (PROJECT / 'SOURCE-BUILD.md').read_bytes())
        for name in ('.github/AGENTS.md', 'game-data/AGENTS.md'):
            put(self.project, name, (PROJECT / name).read_bytes())
        put(self.project, 'config/launcher-defaults.ini', '[launcher]\ntextures=\nlanguage=japanese\ntext_package=\nui_text_package=\nprofile=desktop-fhd\nuser_data=user-data\n')
        for name in ['tools/package_port.py', 'tools/build_windows.py', 'tools/windows_toolchain.py', 'tools/native_plan.py',
                     'native/port_launcher.cpp']:
            put(self.project, name, 'original owned source\n')
        catalog = json.loads((PROJECT / 'assets/fonts/profiles.json').read_bytes())
        for row in catalog['profiles']:
            for key, pin in [('file', 'sha256'), ('license_file', 'license_sha256')]:
                row[pin] = port.digest(put(self.project, row[key], 'invented fixture ' + row[key]))
            if 'copyright_file' in row:
                put(self.project, row['copyright_file'], 'invented font notice')
        json_put(self.project, 'assets/fonts/profiles.json', catalog)
        self.runtime.mkdir()
        self.git(self.runtime, 'init', '-q')
        put(self.runtime, 'LICENSE', 'invented runtime license')
        put(self.runtime, 'runtime/src/ipu/NOTICE', 'invented IPU notice')
        put(self.runtime, 'CMakeLists.txt', '# base runtime\n')
        self.git(self.runtime, 'add', '.')
        self.git(self.runtime, '-c', 'user.name=Fixture', '-c', 'user.email=fixture@example.invalid', 'commit', '-qm', 'base')
        put(self.runtime, 'CMakeLists.txt', '# patched runtime\n')
        for name in port.EMBEDDED_ENTRY_SOURCES:
            put(self.project, name, '// disc.at1layout' if name == 'native/port_launcher.cpp' else '// fixture')
        put(self.runtime, 'host/settings.hpp', '// fixture')
        put(self.runtime, 'host/quickmenu.hpp', '// fixture')
        self.runtime_identity = self.bind_source(self.runtime, 'runtime-text-binding')
        put(self.nb, 'ArTonelico.exe', image(['SDL2.dll', 'KERNEL32.dll']))
        put(self.nb, 'SDL2.dll', image(['USER32.dll']))
        put(self.nb, 'libc++.dll', image(['libunwind.dll']))
        put(self.nb, 'libunwind.dll', image(['KERNEL32.dll']))
        put(self.nb, 'libwinpthread-1.dll', image(['api-ms-win-crt-stdio-l1-1-0.dll']))
        self.native_receipt = {'status': 'built', 'platform': 'windows-x64',
                               'runtime_revision': self.runtime_identity['revision'], 'runtime_source': self.runtime_identity,
                               'elf_sha256': port.RESOURCE_ELF_SHA, 'build_profile': 'at1-native-pc-v1',
                               'entrypoint': dict(port.EMBEDDED_PLAYER_ENTRY),
                               'entrypoint_game_data': {'magic': 'AT1LAY01', 'requires': ['system/memory.at1data', 'disc.at1layout']},
                               'entrypoint_source_files': {n: port.digest(self.project / n) for n in port.EMBEDDED_ENTRY_SOURCES},
                               'canonical_native_sources': {'native/at1_player_settings.hpp': port.digest(self.project / 'native/at1_player_settings.hpp')}, 'payload': {n: port.binding(self.nb / n) for n in port.RUNTIME_FILES},
                               'build_driver': {'path': '/historical/build_windows.py', **port.binding(self.project / 'tools/build_windows.py')}}
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        for name in ('LICENSE.TXT', 'x86_64-w64-mingw32/share/mingw32/COPYING.MinGW-w64-runtime.txt',
                     'x86_64-w64-mingw32/share/mingw32/COPYING.winpthreads.txt'):
            put(self.mingw, name, 'invented SDK license')
        put(self.sdl, 'include/SDL2/SDL.h', 'invented SDL license')
        for name in ('LICENSE.MIT', 'LICENSE.APACHE', 'NOTICE'):
            put(self.notices, name, 'invented reviewed vulkan license/notice fixture')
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
        return {'environment': 'PS2_NATIVE_TEXTURES', 'backend': 'native-vulkan',
                'source_files': {name: port.digest(self.project / name)
                                 for name in port.HD_NATIVE_SOURCES}}

    def call(self, *extra, source=False, success=True):
        command = [sys.executable, '-B', str(PROJECT / 'tools/package_port.py'), '--source-only' if source else '--player',
                   '--project', str(self.project), '--runtime-source', str(self.runtime),
                   '--runtime-binding', str(self.project / 'config/runtime-text-binding.json'),
                   '--destination', str(self.destination)]
        if not source:
            for flag, value in [('runtime-build', self.nb),
                                ('mingw-root', self.mingw), ('sdl-root', self.sdl), ('vulkan-notices', self.notices)]:
                command += ['--' + flag, str(value)]
        process = subprocess.run(command + list(extra), capture_output=True, text=True)
        self.assertEqual(process.returncode, 0 if success else 2, (process.stdout, process.stderr))
        return json.loads(process.stdout)

    def refused(self, fragment, *extra, **kwargs):
        before = self.destination.read_bytes() if self.destination.exists() else None
        result = self.call(*extra, success=False, **kwargs)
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

    def reject_rewritten(self, changes, message, manifest_change=None):
        replacement = self.rewrite_archive(changes, manifest_change)
        with self.assertRaisesRegex(ValueError, message) as caught:
            port.verify_archive(replacement)
        return str(caught.exception)

    def test_player_real_cli_exact_inventory_receipts_and_no_unpack(self):
        before = {p.relative_to(self.root).as_posix() for p in self.root.rglob('*')}
        result = self.call()
        self.assertEqual(result['status'], 'exported')
        self.assertTrue(result['membership_crc_sha256_verified'])
        self.assertFalse(result['game_launched'])
        self.assertEqual(result['provenance']['producer_receipts']['runtime'], port.binding(self.nb / 'build-receipt.json'))
        self.assertIn('native/at1_program_image.hpp', result['provenance']['project_build_inputs']['launcher_sources'])
        self.assertEqual({p.relative_to(self.root).as_posix() for p in self.root.rglob('*')} - before, {self.destination.name})
        with zipfile.ZipFile(self.destination) as archive:
            names = set(archive.namelist())
            self.assertTrue({*port.RUNTIME_FILES, *self.native_receipt['font_assets'], 'NOTICES.md'} <= names)
            for name in ('Japanese.at1pack', 'localization/ja/crystal-help.lang'):
                self.assertEqual(archive.read(name), (PROJECT / name).read_bytes())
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
                message = self.reject_rewritten({member: None}, 'required archive inventory missing')
                self.assertIn(member, message)

    def test_source_ui_layout_rejects_rehashed_profile_or_header_drift(self):
        self.call(source=True)
        helper=port.build_helper().ui_layout_tools()
        profile=json.loads((self.project/helper.PROFILE).read_bytes())
        profile['placements']['field.encounter']['offset_x']=24
        # The verifier uses its local trusted helper, not executable bytes from
        # the archive, even when the archive advertises a different generator.
        mismatch = 'archive UI layout generated header mismatch'
        self.reject_rewritten({helper.PROFILE: json.dumps(profile).encode(),
                               'tools/ui_layout.py': b'raise RuntimeError("archive helper must never execute")\n'}, mismatch)
        header=helper.render_header(profile).encode();sha=hashlib.sha256(header).hexdigest()
        public, = helper.HEADERS

        def rebind(manifest):
            manifest['provenance']['canonical_native_sources'][public] = sha

        self.reject_rewritten({public: header}, mismatch, rebind)
        for content in (b'{"format":"at1-ui-layout-v1","format":"at1-ui-layout-v1"}',
                        b' '*(helper.MAX_BYTES+1)):
            with self.subTest(invalid_profile_bytes=len(content)):
                self.reject_rewritten({helper.PROFILE:content}, 'archive UI layout profile (?:invalid|size bound)')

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
        self.refused('native compilation source provenance drift')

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
        outside = put(self.root, 'outside.dll', image(['USER32.dll']))
        (self.nb / 'SDL2.dll').symlink_to(outside)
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

    def test_missing_vulkan_notices_is_explicit_blocker(self):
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
        owners = {'at1_adx_decoder.cpp': 'audio', 'upstream/runtime/core/runtime/include/at1_surface_resources.hpp': 'resource',
                  'at1_resource_package.cpp': 'resource', 'at1_resource_file.hpp': 'resource',
                  'at1_resource_file.cpp': 'resource'}
        for source in (False, True):
            self.call(source=source)
            for name, mode in owners.items():
                public = name if name.startswith('upstream/') else 'native/' + name
                runtime_member = public.startswith('upstream/runtime/')
                changes = {public: None} if source and not runtime_member else {}
                with self.subTest(source=source, member=public):
                    if source:
                        # Honest membership omission with the canonical pin retained.
                        reason = ('archive complete runtime source inventory mismatch' if runtime_member
                                  else 'required archive inventory missing')
                        self.assertIn(public, self.reject_rewritten({public: None}, reason))

                    # Core membership is checked before the canonical pin. Keep
                    # its bytes here so the second mutation reaches that gate.
                    def erase_evidence(manifest):
                        p = manifest['provenance']
                        p['canonical_native_sources'].pop(public)

                    self.reject_rewritten(changes, 'archive complete native source inventory mismatch', erase_evidence)
            replacement = self.rewrite_archive({}, lambda m: m['provenance'].update(
                runtime_source={'modified_files': m['provenance']['runtime_source']['modified_files']}))
            with self.assertRaisesRegex(ValueError, '^complete current source-tree inventory required$'):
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
        template = 'tests/input/field.cpp.in'
        put(self.project, template, b'int compare() { return EXPECTED; }\n')
        put(self.project, 'localization/RU_OPENING.md', '# Separate translation kit and user-owned ISO required\n')
        result = self.call(source=True)
        self.assertEqual(result['kind'], 'source')
        with zipfile.ZipFile(self.destination) as archive:
            names = set(archive.namelist())
            self.assertIn('tools/package_port.py', names)
            self.assertIn('tools/probe_portable.py', names)
            self.assertEqual(archive.read(template), (self.project / template).read_bytes())
            for name in ('at1_text_bootstrap.cpp', 'at1_text_overlay.cpp'):
                self.assertIn('native/' + name, names)
            self.assertLessEqual(set(port._NATIVE_SOURCES.CANONICAL_SOURCES), names)
            self.assertIn('localization/RU_OPENING.md', names)
            self.assertEqual(archive.read('SOURCE-BUILD.md'), (self.project / 'SOURCE-BUILD.md').read_bytes())
            self.assertFalse(any(n.startswith('upstream/gs/') for n in names))
            self.assertNotIn('localization/workbook.json', names)
            self.assertFalse(any(Path(n).suffix in port.FORBIDDEN_SUFFIXES for n in names))
            self.assertFalse(any('/shadercache/' in n or n.startswith('private/') for n in names))
            self.assertEqual({n for n in names if n.startswith('localization/')},
                             {'localization/RU_OPENING.md', 'localization/README.md', port.PC_SETTINGS_TEXT_SAMPLE,
                              *port.CAMPAIGN_TARGETS, 'localization/ru-campaign/README.md', 'localization/ja/crystal-help.lang',
                              'localization/ru-opening/menu-labels.json',
                              'localization/ru-opening/typeface/DaysOne-Regular.ttf',
                              'localization/ru-opening/typeface/OFL.txt'})

    def test_source_keeps_scoped_instructions_without_ci_or_game_data(self):
        allowed = {'.github/AGENTS.md', 'game-data/AGENTS.md'}
        excluded = ('.github/workflows/ci.yml', '.github/notes.md', 'game-data/boot.elf',
                    'game-data/system/memory.at1data', 'game-data/database/items.at1db',
                    'game-data/disc.at1layout', 'game-data/manifest.json', 'game-data/notes.md')
        for name in excluded:
            put(self.project, name, b'must-not-ship')
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            self.assertEqual({name for name in archive.namelist()
                              if name.startswith(('.github/', 'game-data/'))}, allowed)
            for name in allowed:
                self.assertEqual(archive.read(name), (self.project / name).read_bytes())
        for name in allowed:
            with self.subTest(missing=name):
                self.reject_rewritten({name: None}, 'required archive inventory missing')
        for name in excluded:
            with self.subTest(unexpected=name):
                reason = 'game-data archive inventory mismatch' if name.startswith('game-data/') else 'non-source archive member'
                self.reject_rewritten({name: b'must-not-ship'}, reason)

    def test_invalid_archive_members_refused(self):
        link = zipfile.ZipInfo('link')
        link.external_attr = (stat.S_IFLNK | 0o777) << 16
        for reason, members in (
            ('unsafe relative path', (('../escape', b'x'),)),
            ('duplicate', (('a.txt', b'x'), ('A.txt', b'x'))),
            ('unsafe/duplicate', ((link, 'outside'),)),
        ):
            with self.subTest(reason=reason):
                with zipfile.ZipFile(self.destination, 'w') as archive:
                    for member, content in members:
                        archive.writestr(member, content)
                with self.assertRaisesRegex(ValueError, reason):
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
        self.reject_rewritten({'ArTonelico.exe': None}, 'embedded Windows startup archive inventory mismatch')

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

    def test_source_retains_render_and_settings_dependencies_without_compiler_outputs(self):
        crate = 'upstream/runtime/core/engine/vulkan/'
        names = [crate + path for path in ('Cargo.toml', 'Cargo.lock', 'build.rs', 'include/at1/vulkan.h', 'src/lib.rs')]
        names += ['upstream/runtime/core/runtime/src/render/gpu/visual_publication.hpp']
        expected = {name: (PROJECT / name).read_bytes() for name in names}
        for name, data in expected.items():
            put(self.runtime, name.removeprefix('upstream/runtime/'), data)
        excluded = 'upstream/runtime/core/engine/vulkan/target/debug/build/generated.rs'
        put(self.runtime, 'core/engine/vulkan/.gitignore', '/target/\n')
        put(self.runtime, excluded.removeprefix('upstream/runtime/'), b'compiler output')
        self.rebind_runtime_receipt()
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name, data in expected.items():
                self.assertEqual(archive.read(name), data)
            self.assertNotIn(excluded, archive.namelist())
            self.assertFalse(any(name.startswith(('licenses/renderer/', 'upstream/runtime/core/licenses/renderer/')) for name in archive.namelist()))
            settings = 'native/at1_settings_types.hpp'
            self.assertEqual(archive.read(settings), (PROJECT / settings).read_bytes())
            manifest = json.loads(archive.read('package-manifest.json'))
            self.assertEqual(manifest['provenance']['canonical_native_sources'][settings], port.digest(PROJECT / settings))

    def test_source_retains_vendored_license_and_notice_files(self):
        # Retain third-party notices with non-source suffixes.
        # Their legal texts must survive SOURCE export with non-source suffixes.
        expected = {}
        for name in ('LICENSE', 'LICENSE.MIT', 'LICENSE.BSD-3-Clause', 'LICENCE', 'COPYING.vendor', 'NOTICE'):
            relative = 'third_party/dr_flac/' + name
            expected[relative] = ('unchanged invented license ' + name + '\n').encode()
            put(self.project, relative, expected[relative])
        excluded = ('third_party/dr_flac/LICENSE.elf',
                    'third_party/dr_flac/NOTICE.dds',
                    'third_party/dr_flac/generated/unit_0000.cpp',
                    'third_party/dr_flac/cache.irx',
                    'tests/private/LICENSE.MIT', 'localization/NOTICE')
        for name in excluded:
            put(self.project, name, b'private or non-source fixture')
        self.call(source=True)
        with zipfile.ZipFile(self.destination) as archive:
            for name, contents in expected.items():
                self.assertEqual(archive.read(name), contents)
            self.assertFalse(set(excluded) & set(archive.namelist()))
            self.assertEqual(archive.read(port.FLAC_NOTICE),
                             (self.runtime / 'core' / port.FLAC_NOTICE).read_bytes())
            self.assertEqual(archive.read('upstream/runtime/core/' + port.FLAC_NOTICE),
                             archive.read(port.FLAC_NOTICE))
        self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])


    def test_native_hd_archive_requires_xxhash_notice_even_if_manifest_rewritten(self):
        for source in (True, False):
            with self.subTest(kind='source' if source else 'player'):
                self.call(source=source)
                self.assertTrue(port.verify_archive(self.destination)['membership_crc_sha256_verified'])
                error = self.reject_rewritten({HD_NOTICE: None},
                    'required archive inventory missing|archive complete runtime source inventory mismatch')
                self.assertIn(HD_NOTICE, error)
                self.destination.unlink()

    def test_personalized_ini_rejects_newline_injection(self):
        for value in ['textures\nprofile=steam-deck', 'textures\rprofile=oops', 'x\u2028key=value', ' textures', 'textures ', '']:
            with self.subTest(value=value):
                self.refused('unsafe --textures', '--textures', value)
                self.assertFalse(self.destination.exists())

    def test_source_never_personalized(self):
        self.refused('PLAYER-only', '--textures', 'own-textures', source=True)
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
                self.refused('must be supplied together', *extra)
                self.assertFalse(self.destination.exists())
        for extra in (flags[:2], flags[2:], flags):
            with self.subTest(source_extra=extra):
                self.refused('PLAYER-only', *extra, source=True)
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
                    self.refused('magic mismatch', *self.ru_flags())
                    self.assertFalse(self.destination.exists())
            for short in (b'', original[:7]):
                with self.subTest(path=path.name, length=len(short)):
                    path.write_bytes(short)
                    self.refused('size bound', *self.ru_flags())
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
                self.refused('size bound', *self.ru_flags())
                path.unlink()
                path.mkdir()
                self.refused('regular RU package input required', *self.ru_flags())
                path.rmdir()
                os.mkfifo(path)
                self.refused('regular RU package input required', *self.ru_flags())
                path.unlink()
                path.write_bytes(original)
        self.assertFalse(self.destination.exists())

    def test_ru_missing_and_symlink_inputs_refused(self):
        for path in self.ru_inputs:
            original = path.read_bytes()
            with self.subTest(path=path.name):
                path.unlink()
                self.refused('No such file', *self.ru_flags())
                target = put(self.root, 'real ' + path.name, original)
                path.symlink_to(target)
                self.refused('symlink RU package input refused', *self.ru_flags())
                path.unlink()
                path.write_bytes(original)
        linked = self.root / 'linked RU inputs'
        linked.symlink_to(self.ru_inputs[0].parent, target_is_directory=True)
        flags = self.ru_flags()
        flags[1] = str(linked / self.ru_inputs[0].name)
        self.refused('symlink RU package input refused', *flags)
        self.assertFalse(self.destination.exists())

    def test_ru_defaults_may_not_auto_enable_translation(self):
        path = self.project / 'config/launcher-defaults.ini'
        original = path.read_text()
        for key, value in (('language', 'ru-opening'), ('text_package', 'localization/ru-opening/opening.at1ru'),
                           ('ui_text_package', 'localization/ru-opening/basic-ui.at1ui')):
            with self.subTest(key=key):
                path.write_text(original.replace('\n' + key + '=' + ('japanese' if key == 'language' else '') + '\n',
                                                 '\n' + key + '=' + value + '\n'))
                self.refused('must keep japanese', *self.ru_flags())
        path.write_text(original)

    def test_ru_archive_missing_pair_member_even_if_manifest_rewritten_refused(self):
        self.call(*self.ru_flags())
        for _, name, *_ in port.RU_PACKAGES:
            with self.subTest(name=name):
                self.reject_rewritten({name: None}, 'paired RU PLAYER packages missing')

    def test_source_archive_rejects_ru_and_generated_game_members_even_if_hashed(self):
        self.call(source=True)
        for name in ('localization/ru-opening/opening.at1ru', 'localization/ru-opening/basic-ui.at1ui',
                     'localization/retail-catalog.json', 'localization/ru-opening/basic-ui-ru.source-bound.json',
                     'native/unit_00AF.cpp', 'upstream/runtime/table.cpp', 'original.elf', 'RPK.BIN',
                     'system/memory.at1data', 'database/skills.at1db', 'fonts/retail.at1font'):
            with self.subTest(name=name):
                message = ('archive complete runtime source inventory mismatch'
                           if name.startswith('upstream/runtime/') else 'non-source archive member')
                self.reject_rewritten({name: b'must-not-ship'}, message)

    def test_source_export_refuses_ru_or_generated_members_in_upstream_roster(self):
        for name in ('runtime/opening.at1ru', 'runtime/basic-ui.at1ui', 'runtime/unit_000A.cpp', 'runtime/table.cpp'):
            with self.subTest(name=name):
                path = put(self.runtime, name, 'must-not-ship')
                self.bind_source(self.runtime, 'runtime-text-binding')
                self.refused('non-source upstream member', source=True)
                path.unlink()
        self.bind_source(self.runtime, 'runtime-text-binding')

    def test_complete_build_profile_rejects_wholly_removed_module_groups(self):
        builder = port.build_helper()
        groups = {
            'HD': builder.HD_NATIVE_SOURCES,
            'resource/audio': builder._NATIVE_SOURCES.SLICE_NATIVE_SOURCES,
            'component data': builder._NATIVE_SOURCES.GAME_DATA_NATIVE_SOURCES,
            'settings': {name: name for name in ('native/at1_player_settings.hpp',
                                                  'native/at1_pc_settings_model.hpp',
                                                  'native/at1_pc_settings_text.hpp')},
        }
        with mock.patch.object(builder, '__file__', str(self.project / 'tools/build_windows.py')):
            builder.validate_native_sources(self.runtime)
            for group, members in groups.items():
                files = {self.project / name for name in members}
                files.update(self.runtime / name.removeprefix('upstream/runtime/') for name in members
                             if name.startswith('upstream/runtime/'))
                original = {path: path.read_bytes() for path in files}
                try:
                    for path in files:
                        path.unlink()
                    with self.subTest(group=group), self.assertRaisesRegex(ValueError, 'source missing or not regular'):
                        builder.validate_native_sources(self.runtime)
                finally:
                    for path, data in original.items():
                        path.write_bytes(data)

    def reject_rehashed_compilation(self, field, key, message):
        member = 'diagnostics/build/' + port.COMPILATION_RECEIPT
        with zipfile.ZipFile(self.destination) as archive:
            record = json.loads(archive.read(member))
        if field == 'stages':
            del record[field][key]
        else:
            record[field][key] = '0' * 64
        self.reject_rewritten({member: json.dumps(record).encode()}, message,
                              lambda m: m['provenance'].update(native_compilation=m['files'][member]))

    def test_archive_cannot_drop_a_native_stage_and_rehash_compilation(self):
        self.call()
        for mode in port.compilation_tools().NATIVE_STAGES:
            with self.subTest(stage=mode):
                self.reject_rehashed_compilation('stages', mode,
                    'native compilation stage order/inventory drift|incomplete native compilation')

    def test_player_archive_requires_admitted_raw_compilation_input(self):
        self.call()
        self.reject_rehashed_compilation('input', 'unit_0000.cpp', 'native compilation raw producer/inventory drift')

    def test_every_native_producer_is_required_for_player_export(self):
        path = Path(self.native_receipt['native_compilation']['path'])
        original = path.read_bytes()
        for mode in port.compilation_tools().NATIVE_STAGES:
            record = json.loads(original)
            record['stages'].pop(mode)
            path.write_text(json.dumps(record))
            self.native_receipt['native_compilation'] = {'path': str(path), **port.binding(path)}
            json_put(self.nb, 'build-receipt.json', self.native_receipt)
            with self.subTest(producer=mode):
                self.refused('incomplete native compilation' if mode == 'screen' else
                             'native compilation stage order/inventory drift')
        path.write_bytes(original)
        self.native_receipt['native_compilation'] = {'path': str(path), **port.binding(path)}
        json_put(self.nb, 'build-receipt.json', self.native_receipt)
        result = self.call('--check')
        self.assertEqual(result['provenance']['native_compilation'], port.binding(path))
        self.assertEqual(set(json.loads(original)['stages']),
                         {mode for mode in port.compilation_tools().NATIVE_STAGES})

    def test_name_source_archive_relocated_real_instrumenter_import_closure(self):
        for name in port.build_helper().texture_label_tools():
            if name.startswith(('tools/', 'config/')):
                put(self.project, name, (PROJECT / name).read_bytes())
        self.call(source=True)
        for member in ('tools/native_plan.py', 'tools/native_input_plan.py'):
            with self.subTest(missing=member):
                self.reject_rewritten({member: None}, 'required archive inventory missing')
        relocated = self.root / 'relocated SOURCE with spaces'
        verifier = port.build_helper().load_tool(PROJECT / 'tools/verify_ru_source_build.py')
        # This small relocation fixture only extracts sources, with no native object build.
        with mock.patch.object(verifier.shutil, 'disk_usage', return_value=mock.Mock(free=3 << 30)):
            evidence = verifier.extract_source(self.destination, relocated, PROJECT, self.root / 'frozen-tools')
        self.assertTrue(evidence['source']['membership_crc_sha256_verified'])
        self.assertEqual(evidence['verification_tool_snapshot_sha256']['package_port.py'],
                         port.digest(PROJECT / 'tools/package_port.py'))
        # Isolated Python and absolute module origins prevent silently borrowing
        # missing imports from the live project's tools or an inherited PYTHONPATH.
        check = """import importlib, pathlib, sys
root = pathlib.Path(sys.argv[1]).resolve()
sys.path.insert(0, str(root / 'tools'))
module = importlib.import_module('native_plan')
ui = importlib.import_module('native_ui_plan')
compiler = importlib.import_module('native_compilation')
for imported in (module, ui, compiler):
    assert pathlib.Path(imported.__file__).resolve() == root / 'tools' / (imported.__name__ + '.py')
assert callable(module.plan_for)
assert ui.active_profile().profile_sha256
sys.argv = [str(root / 'tools/native_compilation.py'), '--help']
compiler.main()
"""
        result = subprocess.run([sys.executable, '-I', '-B', '-c', check, str(relocated)],
                                cwd=relocated, capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('--input', result.stdout)
        self.assertIn('--through', result.stdout)

    def direct_source_args(self):
        return port.parser().parse_args(['--source-only', '--project', str(self.project),
            '--runtime-source', str(self.runtime),
            '--runtime-binding', str(self.project / 'config/runtime-text-binding.json'),
            '--destination', str(self.destination)])

    def direct_ru_player_args(self):
        args = self.direct_source_args()
        args.player, args.source_only = True, False
        for key, value in (('runtime_build', self.nb),
                           ('mingw_root', self.mingw), ('sdl_root', self.sdl), ('vulkan_notices', self.notices)):
            setattr(args, key, value)
        for (key, *_), path in zip(port.RU_PACKAGES, self.ru_inputs):
            setattr(args, key, path)
        return args

    def refuse_after_verify(self, args, mutate, failure=ValueError, message='changed during export'):
        verify = port.verify_archive
        output = Path(os.environ['AGENT_OUT_DIR'])
        before = set(output.glob('*.zip'))

        def race(path):
            result = verify(path)
            mutate()
            return result

        expected = self.assertRaises(failure) if message is None else self.assertRaisesRegex(failure, message)
        with mock.patch.object(port, 'verify_archive', side_effect=race), expected:
            port.export(args)
        self.assertEqual(set(output.glob('*.zip')), before)

    def test_ru_payload_changed_after_zip_is_refused_and_temp_removed(self):
        args = self.direct_ru_player_args()
        for source in self.ru_inputs:
            with self.subTest(source=source.name):
                original = source.read_bytes()
                try:
                    self.refuse_after_verify(args, lambda: source.write_bytes(original + b'changed after ZIP verification'))
                    self.assertFalse(self.destination.exists())
                finally:
                    source.write_bytes(original)

    def test_source_changed_after_zip_is_refused_and_temp_removed(self):
        self.refuse_after_verify(self.direct_source_args(),
                                 lambda: put(self.project, 'tools/package_port.py', '# changed after snapshot'))
        self.assertFalse(self.destination.exists())

    def test_destination_created_between_check_and_publish_is_preserved(self):
        self.refuse_after_verify(self.direct_source_args(), lambda: self.destination.write_bytes(b'concurrent owner sentinel'),
                                 FileExistsError, None)
        self.assertEqual(self.destination.read_bytes(), b'concurrent owner sentinel')

    def test_safe_member_windows_aliases(self):
        for name in ['../x', '/x', 'C:/x', 'C:x', 'a\\b', 'a//b', 'a/./b', 'a/../b', 'a.', 'x/NUL.txt', 'x:y', 'a\x00b']:
            with self.subTest(name=name), self.assertRaises(ValueError):
                port.safe_name(name)


if __name__ == '__main__':
    unittest.main(verbosity=2)
