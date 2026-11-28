"""Source-bound retail TIM producer + actual native HD consumer, CPU only.
Run via agent-storage; no game/build/staging. Proprietary slices stay temporary.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import unittest
import test_native_hd as hd

P = Path(__file__).resolve().parents[1]
W = Path('/home/xipong/agent-work-main')
B = W/'builds/ArTonelicoNative/private'
R = B/'runtime-desktop-v2'
ELF_SHA = '2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15'
TIM_SHA = '7972a68bd1b2261bfbe8f68bc8f96502ebe8d2c394b2eac0e0e2a0f5c45122b1'

def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def slices(generated, output):
    # Whole selected functions. Each removed fallthrough has a trap IN PLACE;
    # unknown calls/labels also trap, not host implementations of TIM conversion.
    source = (generated/'unit_0002.cpp').read_text()
    spans = [(0x108e58,0x109180),(0x109798,0x1098a4),(0x109c24,0x109d88),
             (0x109f70,0x109fac),(0x109fac,0x10a064),(0x10a234,0x10a3a8),(0x10a3a8,0x10a534),
             (0x10a8ac,0x10a994),(0x10aabc,0x10abd8)]
    bodies, bindings = [], {}
    for lo, hi in spans:
        raw = source[source.index(f'L_{lo:08X}:'):source.index(f'L_{hi:08X}:')]
        bindings[f'{lo:08x}-{hi:08x}'] = hashlib.sha256(raw.encode()).hexdigest()
        bodies.append(raw + '\nthrow std::runtime_error("removed original fallthrough");\n')
    body = ''.join(bodies)
    labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
    missing = set(re.findall(r'goto (L_[0-9A-F]+);',body))-labels
    body += ''.join(f'{l}: throw std::runtime_error("removed original label {l}");\n' for l in sorted(missing))
    table = re.search(r'const std::uint16_t entries_0002\[4096\] = \{.*?\n\};',source,re.S)[0]
    cases = ''.join(f'case {i}u: goto {label};\n' for i,label in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',source) if label in labels)
    output.write_text('#include "units.hpp"\nnamespace gen { using namespace ps2;\n'+table+
        '\nvoid unit_0002(Cpu &c,std::uint32_t entry,std::uint32_t depth) {\ndispatch_entry:\nswitch(entry) {\n'+cases+
        'default: throw std::runtime_error("removed original entry="+std::to_string(entry)+" pc="+std::to_string(c.pc));\n}\n'+body+'}\n}\n')
    return bindings

class HelpTextureNative(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.out = Path(os.environ['AGENT_OUT_DIR'])
        obj = Path(os.environ['AGENT_OBJ_DIR'])
        receipt_path = Path(os.environ.get('AT1_NATIVE_BUILD_RECEIPT',
            B/'native-windows/retail-2f0a3fe2-native-remaster-v16m/build-receipt.json'))
        receipt = json.loads(receipt_path.read_text())
        cls.generated = Path(receipt['generated'])
        cls.elf = Path(receipt['elf'])
        cls.tim = B/'localization/ru-opening/texture-localization/tim-inventory/sources/r0554-mroot.tim'
        assert sha(cls.elf) == ELF_SHA and sha(cls.tim) == TIM_SHA
        assert sha(cls.generated/'unit_0002.cpp') == '14e4a1d45e66ec1df1aef4c3e7e66c874e1c5160f15ec4a9a070a81eac49acc5'
        binding = slices(cls.generated, obj/'help_tim_slices.hpp')
        # Small lexical include overlay: links to unchanged runtime dependencies,
        # canonical HD files only. No copied source tree or live R writes.
        overlay = obj/'overlay'
        gpu = overlay/'runtime/src/gs/gpu'
        gpu.mkdir(parents=True)
        for p in (R/'runtime/src/gs/gpu').iterdir():
            if p.is_file(): (gpu/p.name).symlink_to(p)
        for name in ('at1_hd_textures.cpp','at1_hd_textures.hpp','at1_hd_gpu.inc'):
            (gpu/name).unlink(missing_ok=True)
            (gpu/name).symlink_to(P/'native'/name)
        (gpu/'at1_hd_xxhash.h').unlink(missing_ok=True)
        (gpu/'at1_hd_xxhash.h').symlink_to(P/'upstream/runtime/runtime/src/gs/gpu/at1_hd_xxhash.h')
        (gpu/'replacement_stream.hpp').unlink(missing_ok=True)
        (gpu/'replacement_stream.hpp').symlink_to(P/'native/at1_hd_replacement_stream.hpp')
        for p in (R/'runtime/src/gs').iterdir():
            if p.is_file(): (gpu.parent/p.name).symlink_to(p)
        for p in (R/'runtime/src').glob('*.hpp'):
            (gpu.parent.parent/p.name).symlink_to(p)
        (overlay/'host').symlink_to(R/'host', target_is_directory=True)
        (obj/'help_hd_helpers.hpp').write_text((P/'tests/native_hd_cpu.cpp').read_text().replace('int main(', 'int existing_hd_main('))
        cls.flags = ['-std=c++20','-O1','-g','-DPS2_GPU','-ffp-contract=off','-pthread',
                     '-ffunction-sections','-fdata-sections','-Wl,--gc-sections','-Wall','-Wextra','-Werror',
                     '-Wno-unused-function','-Wno-unused-label','-Wno-missing-field-initializers']
        if os.environ.get('AT1_HD_SANITIZE') == '1':
            cls.flags += ['-fsanitize=address,undefined','-fno-omit-frame-pointer','-no-pie']
        cls.includes = ['-I'+str(p) for p in (obj,cls.out,gpu,overlay/'runtime/src',R/'runtime/src',R/'runtime/include',
                          cls.generated,P/'native',P/'src',P/'tests',W/'toolchains/ps2-native-deps/windows-x64/wgpu-native/include')]
        cls.gpu = gpu
        cls.binary = cls.compile(P/'tests/help_texture_native_cpu.cpp','help-native')
        cls.old = cls.compile(P/'tests/native_hd_cpu.cpp','existing-hd')
        cls.binding = dict(elf_sha256=ELF_SHA,tim_sha256=TIM_SHA,generated=str(cls.generated),
            generated_unit_sha256=sha(cls.generated/'unit_0002.cpp'),original_spans=binding,
            canonical_sources={str(p.relative_to(P)):sha(p) for p in [P/'native/at1_hd_textures.cpp',P/'native/at1_hd_textures.hpp',
                P/'native/at1_hd_replacement_stream.hpp',P/'native/at1_hd_gpu.inc',P/'native/at1_hd_sampling.wgsl',
                Path(__file__),P/'tests/help_texture_native_cpu.cpp']},runtime='CPU fake CAPI, not game/GPU')


    @classmethod
    def compile(cls, source, name, implementation=None):
        binary = cls.out/name
        cmd = [*shlex.split(os.environ.get('CXX','clang++')),*cls.flags,*cls.includes,str(source),
               str(implementation or cls.gpu/'at1_hd_textures.cpp'),'-o',str(binary)]
        p = subprocess.run(cmd,capture_output=True,text=True,timeout=240)
        if p.returncode: raise RuntimeError(p.stdout+p.stderr)
        return binary

    def run_fixture(self, binary, args, env=None):
        child = {k:v for k,v in os.environ.items() if not k.startswith('PS2_')}
        if env: child.update(env)
        p = subprocess.run([str(binary),*map(str,args)],env=child,capture_output=True,text=True,timeout=120)
        self.assertEqual(p.returncode,0,p.stdout+p.stderr)
        return p

    def test_original_help_tim_and_truecolor_producer_to_exact_key_and_planner(self):
        p = self.run_fixture(self.binary,[self.elf,self.tim,self.out/'help'])
        self.assertIn('HELP_TEXTURE_NATIVE PASS',p.stdout)
        (self.out/'help-native-source-receipt.json').write_text(json.dumps({**self.binding,'result':p.stdout},indent=2)+'\n')
        print(p.stdout.strip())

    def test_original_indexed_keys_coherence_clut_arena_regressions(self):
        for mode in (0,1,2):
            p = self.run_fixture(self.old,[self.out/f'old-{mode}'],{'PS2_GPU_SUBMIT_THREAD':str(mode)})
            self.assertIn('NATIVE_HD_CPU PASS',p.stdout)
        print('existing indexed/hash-abort/history/planner/LRU/BC: PASS modes=0,1,2')

    @unittest.skipUnless(os.environ.get('AT1_HD_BASELINE_RED') == '1','optional immutable V16j red control')
    def test_v16j_truecolor_gap_red_control(self):
        source = os.environ.get('AT1_HD_BASELINE_SOURCE')
        if not source:
            self.skipTest('RED control requires explicit immutable AT1_HD_BASELINE_SOURCE, not mutable runtime mirror')
        old = Path(source).resolve(strict=True)
        self.assertEqual(sha(old),'6b1f20c50d41538375b2c78b2b0ed56384234a62f908b84792771f3e54bc1f80')
        binary = self.compile(P/'tests/help_texture_native_cpu.cpp','help-v16j-red',old)
        p = subprocess.run([str(binary),str(self.elf),str(self.tim),str(self.out/'red')],capture_output=True,text=True,timeout=120)
        self.assertEqual(p.returncode,1,p.stdout+p.stderr)
        self.assertIn('HELP_INDEXED_KEY 7a3c5b93298b9b3d-24391f87fedbe778-00002213',p.stdout)
        self.assertIn('CT32 truecolor lookup missing or wrong byte stream',p.stderr)
        (self.out/'help-v16j-red.json').write_text(json.dumps({'source_sha256':sha(old),'exit':p.returncode,
            'stdout':p.stdout,'stderr':p.stderr[-3000:]},indent=2)+'\n')
        print('immutable V16j red control: indexed help key accepted; CT32 refused as expected')

    def test_existing_shader_and_no_pack_upload_present(self):
        # Reuse affected tests without invoking their full-tree staging helper.
        backend = hd.NativeHD()
        backend.out, backend.compile = self.out, self.compile
        backend.test_production_wgsl_bc_and_fractional_sampling_arithmetic()
        backend.test_unchanged_no_pack_upload_copy_readback_and_presentation()

    def test_frozen_15_source_keys_stay_exact(self):
        q = B/'localization/ru-opening/texture-localization/work-next'
        witness = json.loads((q/'source-key-witness.json').read_text())
        catalog = json.loads((q/'coverage-inventory.json').read_text())
        by_id = {r['id']:r for r in catalog['entries'] if 'id' in r}
        source = q/'source-upload-key-cpu.cpp'
        self.assertEqual(sha(source),witness['pipeline_sha256']['fixture'])
        binary = self.compile(source,'frozen-source-keys')
        matches = []
        for row in witness['rows']:
            asset = by_id[row['id']]
            path = q.parent/asset['source_directory']/asset['source_tm2']
            self.assertEqual(sha(path),row['source_sha256'])
            result = self.run_fixture(binary,[path,q/'delivery/textures','--locale'])
            self.assertIn('SOURCE_UPLOAD_KEY '+row['key']+' indexed_match=1',result.stdout)
            self.assertIn('LOCALE_NO_HD_READBACK PASS',result.stdout)
            matches.append({'id':row['id'],'key':row['key']})
        self.assertEqual(len(matches),15)
        (self.out/'frozen-15-native-keys.json').write_text(json.dumps(matches,indent=2)+'\n')
        print('frozen pack exact source keys: PASS 15/15, locale-only DDS load/readback')

if __name__ == '__main__': unittest.main()
