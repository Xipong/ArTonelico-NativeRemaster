"""Source candidates and immutable image/palette content evidence.
No claim of original GIF producer execution, pointer lineage or native 2D pixels.
Optional AT1_SOURCE_ISO verifies the original FP/LZR bytes read-only via block CRCs.
"""

import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import hashlib
import json
import os
import struct
import subprocess
import unittest
import tempfile

from native_fixture_build import NativeProgram, ROOT, SANITIZERS, SECTIONS, WARNINGS, run_native
sys.path.insert(0, str(ROOT / 'tools'))
import artonelico_resources as ar
import asset_registry as registry
import build_native_resources as producer
import at1_iso_root as gd
import resource_profile as profile
from test_native_resource_manifest import literal_lzr


def source_fixture(out, formats=((0x14, 4, 16, 4), (0x13, 5, 256, 8), (0, 3, 0, 32))):
    members, pack = [], bytearray()
    refs = out / 'references'
    for i, (psm, image_type, count, bits) in enumerate(formats):
        w, h = 32, 16
        image = bytes((k * 73 + i) & 255 for k in range(w * h * bits // 8))
        palette = b''.join(struct.pack('<I', 0x80000000 | k * 0x010101) for k in range(count))
        b = bytearray(64) + image + palette
        b[:8] = b'TIM2\x04\0\x01\0'
        struct.pack_into('<IIIHH4BHH', b, 16, len(b) - 16, len(palette), len(image), 48,
                         count, 0, 1, 3 if count else 0, image_type, w, h)
        struct.pack_into('<Q', b, 40, (1 << 14) | (psm << 20) | (5 << 26) | (4 << 30))
        logical = f'res/TIM/arbitrary/a-"{i}.tm2'
        compressed = literal_lzr(bytes(b))
        sector = (len(pack) + 2047) // 2048
        pack.extend(bytes(sector * 2048 - len(pack)))
        members.append(ar.Entry(logical + '.lzr', sector, len(compressed)))
        pack.extend(compressed)
        p = refs / logical
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(b)
    root = ar.Entry('fpack/arbitrary-"source.fp', 73, len(pack))
    return producer.encode_package(members, bytes(pack), refs, root=root, root_ordinal=191,
                                   table_offset=0x200, member_ordinals=[3 + i * 5 for i in range(len(members))])


def provenance_program(out, bindings, *, direct=False):
    cases = []
    for file, binding, expected in bindings:
        strings = [binding[k] for k in ('elf_sha256', 'blob_sha256', 'pack_sha256')]
        ints = [binding[k] for k in ('blob_bytes', 'asset_count', 'root_ordinal', 'root_sector',
                                     'root_size', 'inner_elf_offset')]
        cpp = ','.join([*map(json.dumps, strings), *(str(i) + 'u' for i in ints), json.dumps(binding['root_name'])])
        cases.append('{%s,{%s},{%s}}' % (json.dumps(file), cpp, ','.join(map(json.dumps, expected))))
    (out / 'source_provenance_cases.hpp').write_text(
        'struct SourceCase { const char *file; PackageBinding binding; std::vector<std::string> ids; };\n'
        'static const SourceCase source_cases[] = {\n' + ',\n'.join(cases) + '\n};\n')
    runtime = ROOT / 'upstream/runtime/runtime'
    gpu = runtime / 'src/render/gpu'
    debug = () if direct else ('-g',)
    if not direct and os.environ.get('AT1_RESOURCE_SANITIZE') == '1':
        debug += (*SANITIZERS, '-fno-omit-frame-pointer')
    return NativeProgram(
        sources=('tests/resources/resource_provenance_cpu.cpp', gpu / 'at1_hd_textures.cpp',
                 'native/at1_native_resources.cpp', 'native/at1_resource_package.cpp', 'native/at1_resource_file.cpp'),
        includes=(out, gpu, runtime / 'src', runtime / 'include', 'upstream/runtime/engine/include',
                  'native', 'src', 'tests', 'upstream/runtime/core/engine/vulkan/include'),
        flags=('-O1', *debug, '-ffp-contract=off', '-pthread', *SECTIONS, *WARNINGS,
               '-Wno-unused-function', '-Wno-missing-field-initializers'),
        compiler='g++', link=('-Wl,--gc-sections',), timeout=180,
    ).build(out / ('direct-color-source' if direct else 'source-provenance'))


class ResourceProvenance(unittest.TestCase):
    def setUp(self):
        owned = tempfile.TemporaryDirectory(prefix='native-resource-', dir=os.environ.get('AGENT_OUT_DIR'))
        self.addCleanup(owned.cleanup)
        self.out = Path(owned.name)

    def test_direct_color_source_replacements_without_filename_key(self):
        # One narrow implementation-sprint check, not the retail/full campaign.
        out = self.out
        blob, receipt = source_fixture(out, formats=((2, 1, 0, 16), (10, 1, 0, 16),
                                                    (1, 2, 0, 24), (0, 3, 0, 32)))
        (out / 'direct-color.at1res').write_bytes(blob)
        binary = provenance_program(out, [('direct-color.at1res', receipt, [])], direct=True)
        run_native(binary, out, '--direct-color', drop_prefixes=('PS2_',),
                   environment={'PS2_AT1_SOURCE_TRACE': '0'}, expect=('DIRECT_COLOR_SOURCE PASS',))

    def test_source_package_image_palette_and_replacement_selection(self):
        out = self.out
        blob, receipt = source_fixture(out)
        (out / 'arbitrary.at1res').write_bytes(blob)
        defaults = profile.load_profile()['default_package']
        font = ROOT / 'game-data/fonts.at1res'
        raw = font.read_bytes()
        ids = []
        for i in range(defaults['asset_count']):
            name = raw[128 + i * 224:128 + i * 224 + 64].split(b'\0')[0].decode('ascii')
            ids.append(registry.asset_id(('RPK.BIN', defaults['root_name']), name))
        binary = provenance_program(out, [
            ('arbitrary.at1res', receipt, [r['asset_id'] for r in receipt['assets']]),
            (str(font), defaults, ids),
        ])
        for args, marker in (((), 'RESOURCE_PROVENANCE PASS'), (('--source-keys',), 'SOURCE_PUBLICATION PASS')):
            run_native(binary, out, *args, timeout=90, drop_prefixes=('PS2_',),
                       environment={'PS2_AT1_SOURCE_TRACE': '0'}, expect=(marker,))
        bad = subprocess.run([binary, out, '--unknown'], capture_output=True, text=True, timeout=10)
        self.assertNotEqual(bad.returncode, 0)
        self.assertIn('unknown fixture mode', bad.stderr)
        profile.validate_manifest(ROOT)
        from native_header_delivery import check_resource_header
        check_resource_header('at1_resource_identity.hpp')

    @unittest.skipUnless(os.environ.get('AT1_SOURCE_ISO'), 'AT1_SOURCE_ISO required for original retail source verification')
    def test_readonly_retail_pak_elf_fp_lzr_and_bundled_tim2(self):
        pak = gd.IsoReader(Path(os.environ['AT1_SOURCE_ISO']))
        self.addCleanup(pak.close)
        self.assertEqual(pak.logical_bytes, gd.ISO_BYTES)
        elf = (ROOT / 'game-data/boot.elf').read_bytes()
        start, size, directory = gd.root_files(pak)['SLPS_256.04']
        self.assertFalse(directory)
        self.assertEqual(pak.read(start, size), elf)
        # Parse the original ISO root, not a guessed RPK LBA.
        pvd = pak.read(16 * 2048, 2048)
        lba, size = struct.unpack_from('<I', pvd, 158)[0], struct.unpack_from('<I', pvd, 166)[0]
        directory = pak.read(lba * 2048, size)
        at, matches = 0, []
        while at < len(directory):
            length = directory[at]
            if not length:
                at = (at // 2048 + 1) * 2048
                continue
            self.assertGreaterEqual(length, 34)
            self.assertLessEqual(at + length, len(directory))
            record = directory[at:at + length]
            if record[33:33 + record[32]].split(b';')[0] == b'RPK.BIN':
                matches.append((struct.unpack_from('<I', record, 2)[0], struct.unpack_from('<I', record, 10)[0]))
            at += length
        self.assertEqual(len(matches), 1)
        rpk_lba, rpk_bytes = matches[0]
        p = profile.load_profile()
        roots = ar.read_elf_index(elf, rpk_bytes)
        tables = registry.fp_tables(elf, roots, p)
        selected = [row for row in tables if row[1].name == p['default_package']['root_name']]
        self.assertEqual(len(selected), 1)
        _, root, _, _, members = selected[0]
        source = pak.read(rpk_lba * 2048 + root.offset, root.size)
        self.assertEqual(ar.digest(source), p['default_package']['pack_sha256'])
        blob = (ROOT / 'game-data/fonts.at1res').read_bytes()
        self.assertEqual(ar.digest(blob), p['default_package']['blob_sha256'])
        for i, member in enumerate(members):
            row = 128 + i * 224
            offset, count = struct.unpack_from('<I', blob, row + 144)[0], struct.unpack_from('<I', blob, row + 140)[0]
            encoded = source[member.offset:member.offset + member.size]
            self.assertEqual(hashlib.sha256(encoded).digest(), blob[row + 152:row + 184])
            self.assertEqual(ar.decompress_lzr(encoded), blob[offset:offset + count])
            self.assertEqual(blob[row:row + 64].split(b'\0')[0].decode(), member.name)
        print(f'RETAIL_SOURCE PASS original_boot=exact rpk_lba={rpk_lba} fp={root.name} members={len(members)} '
              f'fp_sha256={ar.digest(source)} original_gif_producer=NOT_OBSERVED')


if __name__ == '__main__':
    unittest.main()
