"""Loop mapping value contract is independent of guest memory and capture owners."""
from pathlib import Path
import hashlib
import subprocess
import tempfile
import unittest
ROOT=Path(__file__).resolve().parents[1]

class LoopContract(unittest.TestCase):
    def test_exact_contract_and_mirrors(self):
        h=(ROOT/'native/at1_audio_loop_contract.hpp').read_text()
        block=h[h.index('// Independent read-only diagnostics.'): -2]
        self.assertEqual(hashlib.sha256(block.encode()).hexdigest(),
                         'ca81bba2e62a79e933adf3ff5a171149c15b08210155d348d8aec5b51dd0d7b6')
        old=(ROOT/'native/at1_native_music.hpp').read_text()
        self.assertIn('#include "at1_audio_loop_contract.hpp"',old)
        self.assertNotIn('struct LoopMapper',old)
        self.assertIn('inline bool loop_capture_enabled=false;',old)
        for name in ('at1_native_music.hpp','at1_audio_loop_contract.hpp'):
            self.assertEqual((ROOT/'native'/name).read_bytes(),
                             (ROOT/'upstream/runtime/runtime/include'/name).read_bytes())
        self.assertEqual((ROOT/'native/at1_audio_loop.inc').read_bytes(),
                         (ROOT/'upstream/runtime/runtime/include/at1_audio_loop.inc').read_bytes())
        for tool in ('build_windows.py','package_port.py','instrument_audio_units.py'):
            self.assertIn('at1_audio_loop_contract.hpp',(ROOT/'tools'/tool).read_text())

    def test_actual_mapper_without_guest_headers_and_rejection_mutant(self):
        loop=(ROOT/'native/at1_audio_loop.inc').read_text()
        anchor='\nnamespace {\nstruct LoopOwner'
        self.assertEqual(loop.count(anchor),1)
        # Exercise the live value-only mapper before the capture-owner section.
        # Check its contract and behavior without a pre-split source digest.
        source=(ROOT/'native/at1_native_music.cpp').read_text()
        self.assertEqual(source.count('#include "at1_audio_loop.inc"'),1)
        self.assertEqual(loop.count('LoopMapping LoopMapper::consume('),1)
        body=loop[:loop.index(anchor)]+'\n}\n'
        self.assertNotIn('LoopOwner',body)
        fixture=(ROOT/'tests/native_music_loop_mapper_cpu.cpp').read_text()
        self.assertIn('#include "at1_audio_loop_contract.hpp"',fixture)
        # Reuse the real mapper regression, removing only its all-adapter link stubs.
        for anchor in ('#include "ps2/memory.hpp"\n',
            'namespace ps2 {bool g_watch_on=false;alignas(16) std::uint8_t g_ram[kRamSize]{};std::uint8_t g_spr[kScratchpadSize]{};}\n'):
            self.assertEqual(fixture.count(anchor),1)
            fixture=fixture.replace(anchor,'',1)
        with tempfile.TemporaryDirectory() as td:
            td=Path(td);(td/'ps2').mkdir()
            for name in ('ps2/cpu.hpp','ps2/memory.hpp','at1_native_music.hpp','at1_audio_trace.hpp','at1_audio_contract.hpp'):
                (td/name).write_text('#error mapper contract may not import runtime ownership\n')
            (td/'at1_audio_loop_contract.hpp').write_bytes((ROOT/'native/at1_audio_loop_contract.hpp').read_bytes())
            (td/'consumer.cpp').write_text(fixture)
            prefix='#include "at1_audio_loop_contract.hpp"\n#include <algorithm>\n'
            def run(code):
                (td/'mapper.cpp').write_text(prefix+code)
                exe=td/'check'
                subprocess.run(['g++','-std=c++20','-O0','-Wall','-Wextra','-Werror',
                    '-fsanitize=undefined','-fno-sanitize-recover=all','-I'+str(td),
                    str(td/'consumer.cpp'),str(td/'mapper.cpp'),'-o',str(exe)],check=True)
                return subprocess.run([str(exe)],capture_output=True,text=True,timeout=10)
            actual=run(body)
            self.assertEqual(actual.returncode,0,actual.stderr)
            for name,target,replacement in (
                ('discontinuity','if(e.reason!=0&&e.reason!=5)return fail();',
                 '/* negative test: skip discontinuity rejection */'),
                ('intro seek','t[5]!=(intro ? 0u : start_byte)+std::uint64_t(segment/32)*36',
                 '(!intro && t[5]!=start_byte+std::uint64_t(segment/32)*36)'),
            ):
                with self.subTest(mutant=name):
                    self.assertEqual(body.count(target),1)
                    mutant=run(body.replace(target,replacement,1))
                    self.assertNotEqual(mutant.returncode,0,
                                        f'mapper {name} rejection mutation must be observable')

if __name__=='__main__':unittest.main()
