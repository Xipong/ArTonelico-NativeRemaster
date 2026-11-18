"""Portable manifest/producer/real C++ Package and Session acceptance.

Synthetic LZR uses only independent literal tokens. References are authored
TIM2 bytes, not a second call to the production decoder. The bundled font blob
is read-only. No game, actual AOT allocator, original RPK or GPU is launched.
"""
from __future__ import annotations
import copy
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import artonelico_resources as ar
import asset_registry as registry
import build_native_resources as producer
import resource_profile as profile
import resource_directory


def tim2(seed):
    data = bytearray(68)
    data[:8] = b'TIM2\x04\x00\x01\x00'
    struct.pack_into('<IIIHH4BHH', data, 16, 52, 0, 4, 48, 0, 0, 1, 0, 3, 1, 1)
    struct.pack_into('<I', data, 64, 0x80000000 | seed)
    return bytes(data)


def literal_lzr(data):
    # Two zero flag bits mean one literal. No compressor or production reader
    # participates in creating the independent expected decoded fixture.
    bits = len(data) * 2
    return b'LZR\0' + struct.pack('<III', bits, len(data), len(data)) + bytes((bits + 7) // 8) + data


def package_fixture(root, count):
    references = root / 'references'
    pack = bytearray(count * ar.SECTOR)
    members = []
    expected = []
    for i in range(count):
        logical = f'res/TIM/test/asset-{i:03}.tm2'
        raw = tim2(i + 17)
        compressed = literal_lzr(raw)
        members.append(ar.Entry(logical + '.lzr', i, len(compressed)))
        pack[i * ar.SECTOR:i * ar.SECTOR + len(compressed)] = compressed
        path = references / logical
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(raw)
        expected.append(raw)
    source = ar.Entry('fpack/test.fp', 7, len(pack))
    blob, receipt = producer.encode_package(members, bytes(pack), references, root=source,
        root_ordinal=17, table_offset=0x200, member_ordinals=list(range(count)))
    return blob, receipt, members, bytes(pack), source, references, expected


def write_json(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2) + '\n')


class NativeResourceManifest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix='at1-resource-manifest-')
        cls.addClassCleanup(cls.temp.cleanup)
        cls.out = Path(cls.temp.name)
        cls.profile = profile.load_profile()
        cls.one = package_fixture(cls.out / 'one', 1)
        cls.two = package_fixture(cls.out / 'two', 2)
        cls.many = package_fixture(cls.out / 'many', 12)
        cls.cases = []

        def case(name, data, receipt, accepted, *, rebind=True):
            binding = copy.deepcopy(receipt)
            if rebind:
                binding.update(blob_bytes=len(data), blob_sha256=ar.digest(data))
            (cls.out / (name + '.at1res')).write_bytes(data)
            if accepted:
                resource_directory.export(cls.out/(name+'.at1res'), cls.out/(name+'.at1res.directory'),
                                          binding['blob_sha256'])
            cls.cases.append((name, binding, accepted))

        case('one', *cls.one[:2], True)
        case('two', *cls.two[:2], True)
        case('many', *cls.many[:2], True)
        fonts = (ROOT / 'game-data/fonts.at1res').read_bytes()
        case('retail-fonts', fonts, cls.profile['default_package'], True, rebind=False)
        base, receipt = cls.two[:2]
        edited = bytearray(base)
        row = 128 + 224
        size, at = struct.unpack_from('<II', edited, row + 140)
        edited[at + 64] ^= 1
        edited[row + 184:row + 216] = hashlib.sha256(edited[at:at + size]).digest()
        case('edited-unrebound', edited, receipt, False, rebind=False)
        case('edited-rebound', edited, receipt, True)

        def mutation(name, offset, value, fmt='<I', *, repair_payload_digest=False, binding_updates=None):
            data = bytearray(base)
            if isinstance(value, bytes):
                data[offset:offset + len(value)] = value
            else:
                struct.pack_into(fmt, data, offset, value)
            if repair_payload_digest:
                size, at = struct.unpack_from('<II', data, 128 + 140)
                data[128 + 184:128 + 216] = hashlib.sha256(data[at:at + size]).digest()
            bound = dict(receipt, **(binding_updates or {}))
            case(name, data, bound, False)

        for name, offset, value in (
            ('magic', 0, b'NORES001'), ('version', 8, 2), ('row-size', 16, 223),
            ('header-size', 20, 124), ('payload-start', 24, 0xffffffff),
            ('total-size', 28, len(base) - 1), ('root-ordinal', 32, 18),
            ('root-sector', 36, 8), ('root-bytes', 40, 1), ('member-table', 44, 4),
            ('elf-hash', 48, b'x'), ('source-hash', 80, b'x'), ('header-reserved', 112, 1),
            ('row-ordinal', 128 + 128, 2), ('source-bounds', 128 + 132, 0xffffffff),
            ('zero-source-size', 128 + 136, 0), ('source-size', 128 + 136, 0xffffffff),
            ('zero-decoded-size', 128 + 140, 0), ('decoded-size-limit', 128 + 140, profile.MAX_ASSET_BYTES + 1),
            ('payload-offset', 128 + 144, 128), ('row-flags', 128 + 148, 1),
            ('payload-digest', 128 + 184, b'x'), ('row-reserved', 128 + 216, 1),
            ('source-overlap', 128 + 224 + 132, 0),
            ('payload-overlap', 128 + 224 + 144, receipt['assets'][0]['payload_offset']),
        ):
            mutation(name, offset, value)
        mutation('zero-count', 12, 0, binding_updates={'asset_count': 0})
        mutation('huge-count', 12, 0xffffffff, binding_updates={'asset_count': 0xffffffff})
        mutation('root-limit', 40, profile.MAX_PACKAGE_BYTES + 1,
                 binding_updates={'root_size': profile.MAX_PACKAGE_BYTES + 1})
        for name, raw_source, raw_logical in (
            ('path-traversal', '../outside.tm2.lzr', '../outside.tm2'),
            ('absolute-path', '/outside.tm2.lzr', '/outside.tm2'),
            ('bad-path-component', 'a//b.tm2.lzr', 'a//b.tm2'),
            ('raw-logical-alias', 'a/b.tm2.lzr', 'a/c.tm2'),
            ('non-tim2-name', 'a/b.bin.lzr', 'a/b.bin'),
        ):
            data = bytearray(base)
            data[128:192] = raw_source.encode().ljust(64, b'\0')
            data[192:256] = raw_logical.encode().ljust(64, b'\0')
            case(name, data, receipt, False)
        data = bytearray(base)
        first = receipt['assets'][0]
        data[352:416] = first['original'].lower().encode().ljust(64, b'\0')
        data[416:480] = first['logical'].lower().encode().ljust(64, b'\0')
        case('case-insensitive-duplicate', data, receipt, False)
        mutation('name-padding', 128 + len(first['original']) + 1, b'x')
        mutation('unterminated-name', 128, b'x' * 64)
        mutation('non-ascii-name', 128, b'\x7f')
        at = receipt['assets'][0]['payload_offset']
        for name, offset, value, fmt in (
            ('tim2-magic', at, b'BAD2', '<I'), ('tim2-version', at + 4, b'\x05', '<I'),
            ('tim2-alignment', at + 5, b'\x02', '<I'), ('tim2-count', at + 6, 0, '<H'),
            ('tim2-picture-total', at + 16, 0xffffffff, '<I'),
            ('tim2-picture-header', at + 28, 0xffff, '<H'),
            ('tim2-zero-width', at + 36, 0, '<H'), ('tim2-no-image', at + 24, 0, '<I'),
        ):
            mutation(name, offset, value, fmt, repair_payload_digest=True)
        data = bytearray(base) + b'\0'
        struct.pack_into('<I', data, 28, len(data))
        case('trailing-payload', data, receipt, False)
        for size in (0, 7, 127, len(base) - 1):
            case(f'truncated-{size}', base[:size], receipt, False)
        data = bytearray(base);data[-1] ^= 1
        case('untrusted-rebind', data, receipt, False, rebind=False)
        cls.binary = None

    @classmethod
    def compile(cls):
        if cls.binary:
            return
        compiler = shlex.split(os.environ.get('CXX', 'g++'))
        if not compiler or not shutil.which(compiler[0]):
            raise unittest.SkipTest('C++20 compiler unavailable')
        rows = []
        for name, r, accepted in cls.cases:
            strings = ','.join(json.dumps(r[k]) for k in ('elf_sha256', 'blob_sha256', 'pack_sha256'))
            integers = ','.join(str(r[k]) + 'u' for k in ('blob_bytes', 'asset_count', 'root_ordinal',
                                                       'root_sector', 'root_size', 'inner_elf_offset'))
            rows.append('{%s,%s,{%s,%s},%s}' % (json.dumps(name), json.dumps(name + '.at1res'),
                                               strings, integers, str(accepted).lower()))
        (cls.out / 'resource_manifest_cases.hpp').write_text('static const PackageCase cases[] = {\n' + ',\n'.join(rows) + '\n};\n')
        flags = ['-std=c++20', '-O1', '-g', '-Wall', '-Wextra', '-Werror']
        if os.environ.get('AT1_RESOURCE_SANITIZE') == '1':
            flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-no-pie']
        binary = cls.out / 'resource-manifest'
        command = [*compiler, *flags, *['-I' + str(p) for p in (cls.out, ROOT / 'native',
            ROOT / 'upstream/runtime/runtime/include')], str(ROOT / 'tests/native_resource_manifest_cpu.cpp'),
            str(ROOT / 'native/at1_native_resources.cpp'), str(ROOT / 'native/at1_resource_package.cpp'), str(ROOT / 'native/at1_resource_file.cpp'), '-o', str(binary)]
        result = subprocess.run(command, capture_output=True, text=True, timeout=180)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)
        cls.binary = binary

    def native(self, mode):
        self.compile()
        result = subprocess.run([str(self.binary), mode, str(self.out)], capture_output=True,
                                text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn('NATIVE_RESOURCE_MANIFEST PASS mode=' + mode, result.stdout)
        print(result.stdout.strip())

    def test_cpp_variable_counts_and_rebound_malformed_metadata(self):
        self.native('packages')

    def test_cpp_session_fallback_heap_handoff_state_and_boot_binding(self):
        self.native('sessions')

    def test_cpp_directory_session_updated_binding_and_partial_fallback(self):
        self.native('directories')

    def test_default_manifest_and_runtime_mirrors(self):
        self.assertEqual(ar.digest((ROOT / 'game-data/fonts.at1res').read_bytes()), producer.BLOB_SHA256)
        profile.validate_manifest(ROOT)
        for canonical, staged in (
            ('at1_native_resources.cpp', 'src/at1_native_resources.cpp'),
            ('at1_native_resources.hpp', 'include/at1_native_resources.hpp'),
            ('at1_resource_provider.hpp', 'include/at1_resource_provider.hpp'),
            ('at1_resource_package.hpp', 'include/at1_resource_package.hpp'),
            ('at1_resource_manifest.hpp', 'include/at1_resource_manifest.hpp'),
        ):
            self.assertEqual((ROOT / 'native' / canonical).read_bytes(),
                             (ROOT / 'upstream/runtime/runtime' / staged).read_bytes())

    def test_independent_literal_source_and_selected_original_ordinals(self):
        blob, receipt, members, pack, source, references, expected = self.many
        self.assertEqual(profile.package_binding(receipt, self.profile), 12)
        for row, raw in zip(receipt['assets'], expected):
            self.assertEqual(blob[row['payload_offset']:row['payload_offset'] + row['decoded_size']], raw)
        subset, selected = producer.encode_package([members[2], members[9]], pack, references,
            root=source, root_ordinal=17, table_offset=0x200, member_ordinals=[2, 9])
        self.assertEqual([a['ordinal'] for a in selected['assets']], [0, 1])
        self.assertEqual([a['source_ordinal'] for a in selected['assets']], [2, 9])
        self.assertEqual(selected['assets'][0]['asset_id'], receipt['assets'][2]['asset_id'])
        self.assertEqual(profile.package_binding(selected, self.profile), 2)
        self.assertNotEqual(ar.digest(subset), ar.digest(blob))

    def test_producer_refuses_bad_source_references_and_ordinals(self):
        _, _, members, pack, source, references, _ = self.two
        kwargs = dict(root=source, root_ordinal=17, table_offset=0x200)
        for ordinals in ([0, 0], [1, 0], [-1, 1], [True, 2], [0], [0, profile.MAX_ASSETS]):
            with self.subTest(ordinals=ordinals), self.assertRaises(ValueError):
                producer.encode_package(members, pack, references, member_ordinals=ordinals, **kwargs)
        with self.assertRaises(ValueError):
            producer.encode_package(members, pack[:-1], references, **kwargs)
        with self.assertRaises(FileNotFoundError):
            producer.encode_package(members, pack, references / 'absent', **kwargs)
        altered = bytearray(pack);altered[16] = 0xff
        with self.assertRaises(ValueError):
            producer.encode_package(members, altered, references, **kwargs)
        reference = references / members[0].name.removesuffix('.lzr')
        original = reference.read_bytes()
        try:
            reference.write_bytes(original[:-1] + bytes([original[-1] ^ 1]))
            with self.assertRaisesRegex(ValueError, 'independent TIM2 reference'):
                producer.encode_package(members, pack, references, **kwargs)
        finally:
            reference.write_bytes(original)
        with self.assertRaisesRegex(ValueError, 'requires generated manifest'):
            producer.produce(self.out / 'absent-elf', self.out / 'absent-rpk', references,
                self.out / 'refused.at1res', self.out / 'refused.json', root_name=source.name)
        self.assertFalse((self.out / 'refused.at1res').exists())

    def test_public_manifest_cli_requires_matching_blob_before_new_binding(self):
        receipt = self.out / 'producer-receipt.json'
        write_json(receipt, self.two[1])
        output = self.out / 'cli-manifest.hpp'
        command = [sys.executable, str(ROOT / 'tools/resource_profile.py'), '--receipt', str(receipt),
                   '--output', str(output)]
        missing = subprocess.run(command, capture_output=True, text=True, timeout=30)
        self.assertNotEqual(missing.returncode, 0)
        self.assertFalse(output.exists())
        blob = self.out / 'two.at1res'
        good = subprocess.run([*command, '--blob', str(blob)], capture_output=True, text=True, timeout=30)
        self.assertEqual(good.returncode, 0, good.stderr)
        self.assertEqual(output.read_text(), profile.manifest_header(self.two[1], self.profile))
        checked = subprocess.run([*command, '--blob', str(blob), '--check'], capture_output=True, text=True, timeout=30)
        self.assertEqual(checked.returncode, 0, checked.stderr)
        invalid = dict(self.two[1], blob_sha256='0' * 64)
        write_json(receipt, invalid)
        refused = subprocess.run([*command, '--blob', str(blob), '--check'], capture_output=True, text=True, timeout=30)
        self.assertNotEqual(refused.returncode, 0)
        self.assertIn('blob size/digest', refused.stderr)

    def test_public_asset_catalog_records_decode_status_without_guessing_gpu(self):
        root = self.out / 'catalog-source';root.mkdir()
        raw = tim2(42);encoded = literal_lzr(raw)
        entries = [ar.Entry('res/TIM/test/good.tm2.lzr', 0, len(encoded)),
                   ar.Entry('res/TIM/test/bad.tm2.lzr', 1, 4)]
        rpk = encoded + bytes(2048 - len(encoded)) + b'BAD!'
        (root / 'RPK.BIN').write_bytes(rpk)
        elf = bytearray(4096);elf[:7] = b'\x7fELF\x01\x01\x01'
        struct.pack_into('<HHI', elf, 16, 2, 8, 1)
        struct.pack_into('<I', elf, 28, 52)
        struct.pack_into('<HHH', elf, 40, 52, 32, 1)
        struct.pack_into('<8I', elf, 52, 1, 0, 0x100000, 0x100000, len(elf), len(elf), 7, 4096)
        cursor = 0x600
        for i, entry in enumerate(entries):
            name = entry.name.encode() + b'\0';elf[cursor:cursor + len(name)] = name
            struct.pack_into('<3I', elf, 0x100 + i * 12, 0x100000 + cursor, entry.sector, entry.size)
            cursor += len(name)
        (root / 'SLPS_256.04').write_bytes(elf)
        (root / 'RPK.ID').write_text(''.join(f'{{ "{e.name}", {e.sector}, {e.size}, }},\n' for e in entries))
        output = self.out / 'catalog.json'
        result = subprocess.run([sys.executable, str(ROOT / 'tools/artonelico_resources.py'),
            'asset-catalog', '--root', str(root), '--out', str(output), '--prefix', 'res/TIM/test/'],
            capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr)
        catalog = ar.load_json(output)
        self.assertEqual(catalog['counts'], {'assets': 2, 'gpu_resolved': 0})
        self.assertEqual(catalog['source_binding']['rpk_sha256'], ar.digest(rpk))
        good, bad = catalog['assets']
        self.assertEqual(good['decoded']['sha256'], ar.digest(raw))
        self.assertEqual(good['decoded']['parameters']['pictures'][0]['width'], 1)
        self.assertEqual(bad['decoded']['status'], 'malformed')
        self.assertTrue(bad['diagnostics'])
        for asset in catalog['assets']:
            self.assertEqual(asset['gpu']['status'], 'unresolved')
            self.assertEqual(asset['gpu']['keys'], [])
        self.assertEqual((root / 'RPK.BIN').read_bytes(), rpk)
        self.assertEqual((root / 'SLPS_256.04').read_bytes(), elf)

    def test_selected_receipt_and_generated_header_are_one_build_input(self):
        project = self.out / 'selected-project'
        for name in (*profile.adapter_sources(ROOT), 'native/at1_native_resources.cpp', 'native/at1_native_resources.hpp',
                     'native/at1_native_lzr.cpp', 'native/at1_native_lzr.hpp'):
            target = project / name;target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(ROOT / name, target)
        self.assertEqual(profile.selected_package(project), self.profile['default_package'])
        receipt = copy.deepcopy(self.two[1])
        receipt.update(producer_sha256=ar.digest((ROOT / 'tools/build_native_resources.py').read_bytes()),
                       resource_profile_sha256=ar.digest((project / 'config/native-resource-profile.json').read_bytes()))
        choice = project / 'config/native-resource-package.json'
        write_json(choice, receipt)
        with self.assertRaisesRegex(ValueError, 'manifest differs'):
            profile.validate_manifest(project)
        header = project / 'native/at1_resource_manifest.hpp'
        header.write_text(profile.manifest_header(receipt, self.profile))
        pins = profile.adapter_sources(project)
        self.assertIn('config/native-resource-package.json', pins)
        self.assertEqual(profile.selected_package(project)['asset_count'], 2)
        choice.unlink()
        with self.assertRaisesRegex(ValueError, 'manifest differs'):
            profile.validate_manifest(project)
        receipt['resource_profile_sha256'] = '0' * 64
        write_json(choice, receipt)
        with self.assertRaisesRegex(ValueError, 'profile digest'):
            profile.selected_package(project)

    def test_strict_profile_and_receipt_schema(self):
        alterations = (
            lambda p: p.update(unexpected=1), lambda p: p.update(schema=True),
            lambda p: p['loader'].update(frame_bytes=320),
            lambda p: p['loader'].update(owner='../unit_0000.cpp'),
            lambda p: p['loader'].update(continuation=p['loader']['loader_end']),
            lambda p: p['loader'].update(allocator_entry=p['loader']['loader_entry']),
            lambda p: p['loader'].update(stack_guard_bytes=32 << 20 | 1),
            lambda p: p['fp_descriptors'].update(address=0xffffffff),
            lambda p: p['fp_descriptors'].update(count=True),
            lambda p: p['default_package'].update(asset_count=0),
            lambda p: p['default_package'].update(inner_elf_offset=p['elf_size']),
        )
        for modify in alterations:
            value = copy.deepcopy(self.profile);modify(value)
            with self.subTest(value=value), self.assertRaises(ValueError):
                profile.validate_profile(value)
        path = self.out / 'duplicate-profile.json'
        path.write_text(json.dumps(self.profile).replace('"schema": 1', '"schema": 1, "schema": 1', 1))
        with self.assertRaisesRegex(ValueError, 'Duplicate|duplicate'):
            profile.load_profile(path)
        for mutate in (
            lambda r: r.update(unexpected=1), lambda r: r.update(asset_count=True),
            lambda r: r['assets'][1].update(source_ordinal=0),
            lambda r: r['assets'][1].update(sector=0),
            lambda r: r['assets'][0].update(asset_id='at1:' + '0' * 64),
            lambda r: r['assets'][0].update(gpu={'status': 'resolved', 'keys': ['invented']}),
            lambda r: r['assets'][0].update(payload_offset=0),
            lambda r: r['assets'][0].update(decoded_size=True),
        ):
            value = copy.deepcopy(self.two[1]);mutate(value)
            with self.subTest(value=value), self.assertRaises(ValueError):
                profile.package_binding(value, self.profile)

    def test_real_elf_descriptor_discovery_and_default_font_coordinates(self):
        elf = (ROOT / 'game-data/boot.elf').read_bytes()
        profile.validate_elf(elf, self.profile)
        wrong_heap = copy.deepcopy(self.profile)
        wrong_heap['loader']['minimum_allocation'] += 16
        with self.assertRaisesRegex(ValueError, 'heap boundary'):
            profile.validate_elf(elf, wrong_heap)
        # The complete disc's logical size is a conservative upper bound only;
        # original RPK payload verification is explicitly not claimed here.
        disc_bound = ar.load_json(ROOT / 'game-data/manifest.json')['logical_bytes']
        roots = ar.read_elf_index(elf, disc_bound)
        tables = registry.fp_tables(elf, roots, self.profile)
        self.assertEqual(len(tables), self.profile['fp_descriptors']['count'])
        fonts = [row for row in tables if row[1].name == self.profile['default_package']['root_name']]
        self.assertEqual(len(fonts), 1)
        ordinal, root, _, offset, members = fonts[0]
        default = self.profile['default_package']
        self.assertEqual((ordinal, root.sector, root.size, offset, len(members)),
                         tuple(default[k] for k in ('root_ordinal', 'root_sector', 'root_size', 'inner_elf_offset', 'asset_count')))
        self.assertEqual(len({registry.asset_id(('RPK.BIN', root.name), m.name) for m in members}), len(members))


if __name__ == '__main__':
    unittest.main()

