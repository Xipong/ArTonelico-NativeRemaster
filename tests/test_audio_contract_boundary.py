"""Behavior-preserving public audio contract split; no game or generated assets."""
from pathlib import Path
import ast
import subprocess
import tempfile
import unittest
ROOT = Path(__file__).resolve().parents[1]

class AudioContract(unittest.TestCase):
    def test_provider_header_is_cpu_independent(self):
        with tempfile.TemporaryDirectory() as temp:
            temp = Path(temp)
            (temp/'ps2').mkdir()
            (temp/'ps2/cpu.hpp').write_text('#error provider must not import Cpu layout\n')
            source = temp/'contract.cpp'
            source.write_text(r'''
#include "at1_audio_contract.hpp"
#include <type_traits>
using namespace ps2::at1_native_music;
static_assert(std::is_standard_layout_v<ReplacementRequest>);
static_assert(std::is_same_v<decltype(&configure_replacement),
  bool (*)(std::string_view, ReplacementProvider, void*)>);
static_assert(std::is_same_v<decltype(&replacement_observe),
  void (*)(const ps2::Cpu&, std::uint32_t)>);
static_assert(std::is_same_v<ReplacementProvider,
  bool (*)(void*, const ReplacementRequest&)>);
static_assert(static_cast<int>(ReplacementPhase::Header)==0);
static_assert(static_cast<int>(ReplacementPhase::Pcm)==1);
static_assert(retail_sha256.size()==64);
int main() {
  ReplacementRequest r{};
  return r.archive || r.member || r.sample_rate || r.total_frames || r.frame_offset ||
    r.loop_begin || r.loop_end || !r.left.empty() || !r.right.empty() ||
    !r.original_header.empty();
}
''')
            exe=temp/'contract'
            subprocess.run(['g++','-std=c++20','-Wall','-Wextra','-Werror',
                '-I'+str(temp),'-I'+str(ROOT/'native'),str(source),'-o',str(exe)],check=True)
            subprocess.run([str(exe)],check=True)
            # Compile the actual provider, not merely a stand-in consumer. A poison
            # cpu.hpp makes accidental dependence on the game adapter fail loudly.
            runtime=ROOT/'upstream/runtime/runtime'
            subprocess.run(['g++','-std=c++20','-fsyntax-only','-I'+str(temp),
                '-I'+str(ROOT/'native'),'-I'+str(runtime/'include'),
                str(runtime/'src/iop/native_lossless_game.cpp')],check=True)

    def test_legacy_declarations_and_mirrors(self):
        public=(ROOT/'native/at1_native_music.hpp').read_text()
        self.assertIn('#include "at1_audio_contract.hpp"',public)
        self.assertNotIn('struct ReplacementRequest',public)
        for name in ('at1_native_music.hpp','at1_audio_contract.hpp'):
            self.assertEqual((ROOT/'native'/name).read_bytes(),
                (ROOT/'upstream/runtime/runtime/include'/name).read_bytes())

    def test_staging_and_receipts_include_contract(self):
        # Execute only actual source manifest definitions, never a build.
        scope={}
        tree=ast.parse((ROOT/'tools/build_windows.py').read_text())
        for node in tree.body:
            if not isinstance(node,ast.Assign): continue
            target=node.targets[0]
            if ((isinstance(target,ast.Name) and target.id=='SLICE_NATIVE_SOURCES') or
                (isinstance(target,ast.Subscript) and isinstance(target.value,ast.Name)
                 and target.value.id=='SLICE_NATIVE_SOURCES')):
                exec(compile(ast.Module(body=[node],type_ignores=[]),'manifest','exec'),scope)
        self.assertEqual(scope['SLICE_NATIVE_SOURCES']['native/at1_audio_contract.hpp'],
                         'runtime/include/at1_audio_contract.hpp')
        tree=ast.parse((ROOT/'tools/package_port.py').read_text())
        files=next(n.value for n in tree.body if isinstance(n,ast.Assign) and
                   isinstance(n.targets[0],ast.Name) and n.targets[0].id=='SLICE_NATIVE_FILES')
        self.assertIn('at1_audio_contract.hpp',ast.literal_eval(files))
        instrument=(ROOT/'tools/instrument_audio_units.py').read_text()
        self.assertIn("'native/at1_audio_contract.hpp'",instrument)
        for name in ('build_windows.py','package_port.py'):
            text=(ROOT/'tools'/name).read_text()
            for name in ('at1_audio_contract.hpp','at1_audio_guest_read.inc','at1_audio_trace.inc',
                         'at1_audio_replacement.inc','at1_audio_loop.inc','at1_audio_adx.inc'):
                self.assertIn(repr(name),text)
        for name in ('at1_audio_contract.hpp','at1_audio_guest_read.inc','at1_audio_trace.inc',
                     'at1_audio_replacement.inc','at1_audio_loop.inc','at1_audio_adx.inc'):
            self.assertIn(repr(name),(ROOT/'tools/verify_ru_source_build.py').read_text())

    def test_actual_receipt_validator_rejects_missing_or_drifted_contract(self):
        import hashlib
        import json
        tree=ast.parse((ROOT/'tools/build_windows.py').read_text())
        function=next(n for n in tree.body if isinstance(n,ast.FunctionDef) and
                      n.name=='validate_slice_receipts')
        digest=lambda p:hashlib.sha256(Path(p).read_bytes()).hexdigest()
        binding=lambda p:{'size':Path(p).stat().st_size,'sha256':digest(p)}
        def same_binding(actual,expected,message):
            if actual!=expected: raise ValueError(message)
        names=('at1_native_music.hpp','at1_native_music.cpp','at1_audio_contract.hpp','at1_audio_trace.hpp','at1_audio_loop_contract.hpp',
               'at1_audio_guest_read.inc','at1_audio_trace.inc','at1_audio_replacement.inc','at1_audio_loop.inc','at1_audio_adx.inc')
        mapping={'native/'+n:'runtime/'+('src/' if n.endswith('.cpp') else 'include/')+n for n in names}
        scope={'Path':Path,'json':json,'digest':digest,'file_binding':binding,
               'same_binding':same_binding,'resource_manifest_binding':lambda _: {},
               'SLICE_NATIVE_SOURCES':mapping,'SLICE_RECEIPTS':{'audio':'audio.json'},
               'SLICE_FORMATS':{'audio':'at1-audio-native-block-v8'},
               'SLICE_STEMS':{'audio':'at1_native_music'},'CPP_SUFFIXES':{'.cpp'},'ADX_SOURCES':()}
        exec(compile(ast.Module(body=[function],type_ignores=[]),'validator','exec'),scope)
        with tempfile.TemporaryDirectory() as temp:
            temp=Path(temp); project=temp/'project'; runtime=temp/'runtime'; generated=temp/'generated'
            generated.mkdir()
            for public,staged in mapping.items():
                for path in (project/public,runtime/staged):
                    path.parent.mkdir(parents=True,exist_ok=True)
                    path.write_bytes((ROOT/public).read_bytes())
            script=project/'tools/instrument_audio_units.py';script.parent.mkdir(parents=True)
            script.write_bytes((ROOT/'tools/instrument_audio_units.py').read_bytes())
            (generated/'unit.cpp').write_text('// synthetic generated unit\n')
            canonical={p:digest(project/p) for p in mapping}
            record={'format':'at1-audio-native-block-v8','instrumenter_sha256':digest(script),
                    'input':{'elf_sha256':'invented','files':{'unit.cpp':'input-hash'}},
                    'files':{'unit.cpp':digest(generated/'unit.cpp')},'adapter_sources':dict(canonical)}
            native={'elf_sha256':'invented','resource_manifest':{},'canonical_native_sources':canonical,
                    'audio_hooks':{'script':binding(script),'raw_inputs':{'generated_files':{
                        'unit.cpp':{'sha256':'input-hash'}}}}}
            def save():
                (generated/'audio.json').write_text(json.dumps(record))
                native['audio_hooks']['receipt']=binding(generated/'audio.json')
            save(); validate=scope['validate_slice_receipts']
            result=validate(generated,runtime,native,project)
            self.assertEqual(result['audio']['adapter_sources'],canonical)
            del record['adapter_sources']['native/at1_audio_contract.hpp'];save()
            with self.assertRaisesRegex(ValueError,'adapter source drift'):
                validate(generated,runtime,native,project)
            record['adapter_sources']=dict(canonical);save()
            target=runtime/mapping['native/at1_audio_contract.hpp'];original=target.read_bytes()
            target.write_bytes(original+b'// changed\n')
            with self.assertRaisesRegex(ValueError,'staged source drift'):
                validate(generated,runtime,native,project)
            target.write_bytes(original)
            (project/'native/at1_audio_contract.hpp').write_bytes(original+b'// changed\n')
            with self.assertRaisesRegex(ValueError,'canonical source drift'):
                validate(generated,runtime,native,project)

if __name__=='__main__': unittest.main()
