"""Focused CPU/source evidence for bounded native PC prompt contexts.

Run through agent-storage. Raw AOT copies/builds stay in its disposable output;
retain only source-receipt.json and cpu-result.txt. No game, GPU or host input.
"""
from __future__ import annotations
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import sys
import unittest

import test_native_ui_text as shared
import compile_campaign_targets as campaign

# NUL-inclusive identities independently pinned to the actual ELF, not generated
# from the implementation's allowlist. This is not a bulk game-data fixture.
SOURCES = (
    (0xa368e0,71,'f296929ed5b9afe90688900b7df5f77399d5ce8db441d0daeece7772da430127',0x2cceb0),
    (0xa36928,71,'6b13d7972bb95d6e5c116b53b40a084f38f090573f30c128d02d9bfe95df2ea6',0x2cd138),
    (0xa36970,71,'a87be2a4594cfbaf000c64ea9fad6d985aa1fb3c15bb15bd8e3936f9ddb5194f',0x2cd3f0),
    (0xa3c810,71,'f26184bf81a210861206d5c8b43b275fe46f12cc0bad05dd3385941d1b977871',0x2dc15c),
    (0xa3c868,71,'7bae3beed7d3d79fa89d339c3d0100401dd829bf852f7bd43a258d997092230d',0x2dcb0c),
    (0xa41608,29,'16e12314110a8bfc8a880da2dc751c2833ae743897389595cd799559e0c076cd',0x30ead4),
    (0xa2d550,71,'473ba0c40a714ecef407d0f5af8594b9c5a2429c8bc364504cf2c1efad26a4b9',0x2c8680),
    (0xa3b620,71,'bf162795885f89c1ba78e94dca0b51f5113edf94f83cf7f99fdfe31151eb92c6',0x2d6b38),
    (0xa3b8d0,71,'a2ef9cbc9175d6cb41093e916a57ca8212d13bab49630e4704349a827cd6120a',0x2d6ef4),
    (0xa5f980,37,'2f644e42d4a5adab3e6d04ac040bc6e9d81f0bd0050b846edc61b1732c3bbbca',0x312ef0),
    (0xa5fa18,33,'8cf16d422d19b8ad9f99bf0f944b73975b08138f9d88bb4e9334b14cc39e7138',0x31438c),
)

# Exact producer blocks, through the original setter only. Each successor traps
# before the caller can enter another state or begin an effect.
PRODUCERS = (
    (0xa36928,'0073',0x2cd118,0x2cd144), (0xa36970,'0073',0x2cd3ec,0x2cd3fc),
    (0xa3c810,'0077',0x2dc150,0x2dc168), (0xa3c868,'0077',0x2dcb00,0x2dcb18),
    (0xa41608,'0083',0x30eab0,0x30eae0), (0xa2d550,'0072',0x2c866c,0x2c868c),
    (0xa3b620,'0075',0x2d6b30,0x2d6b44), (0xa3b8d0,'0075',0x2d6eec,0x2d6f00),
    (0xa5f980,'0084',0x312ee8,0x312efc), (0xa5fa18,'0085',0x314384,0x314398),
)
EXTRA_FOOTERS = (
    (0xa3ad60,'0075',0x2d4fbc,0x2d4fcc), (0xa3ad80,'0075',0x2d514c,0x2d515c),
    (0xa3adc8,'0075',0x2d52a0,0x2d52b0), (0xa3ae10,'0075',0x2d55d8,0x2d55e8),
    (0xa3ae58,'0075',0x2d56f0,0x2d5700), (0xa3aeb0,'0075',0x2d640c,0x2d6420),
    (0xa3aef8,'0075',0x2d66cc,0x2d66e0), (0xa3bcd0,'0075',0x2d73f8,0x2d7408),
)


def add_producer_witnesses(staged, output):
    """Reuse shared consumers; append private, trapped producer instruction slices."""
    receipt = shared.make_slices(staged,output)
    spans = {
        '0007': [(0x11e504,0x11e530)],
        '0071': [(0x2c5554,0x2c5570),(0x2c55a8,0x2c55c8),(0x2c568c,0x2c56a8)],
    }
    for _,unit,lo,hi in (*PRODUCERS, *EXTRA_FOOTERS):
        spans.setdefault(unit,[]).append((lo,hi))
    parts = ['\nnamespace prompt_native { using namespace ps2;\n']
    parts += [f'void unit_{u}(Cpu&,std::uint32_t,std::uint32_t);\n' for u in spans]
    entries = {}
    for unit,ranges in spans.items():
        src = (staged/f'unit_{unit}.cpp').read_text()
        body = ''
        for lo,hi in ranges:
            raw = src[src.index(f'L_{lo:08X}:'):src.index(f'L_{hi:08X}:')]
            receipt[f'prompt:{unit}:{lo:08x}-{hi:08x}'] = hashlib.sha256(raw.encode()).hexdigest()
            # Every removed fallthrough traps in its ORIGINAL position. Unknown
            # calls/branches are not success stubs or silently concatenated blocks.
            body += raw + f'L_{hi:08X}: throw std::runtime_error("EXPECTED prompt boundary {hi:08x}");\n'
        labels = set(re.findall(r'^(L_[0-9A-F]+):',body,re.M))
        cases = [(n,l) for n,l in re.findall(r'case (\d+)u: goto (L_[0-9A-F]+);',src) if l in labels]
        # Internal basic blocks are deliberately entered only by this bounded
        # fixture, not added to the production AOT dispatch table.
        for index,(lo,_) in enumerate(ranges):
            label=f'L_{lo:08X}'
            if not any(l==label for _,l in cases):cases.append((str(65536+index),label))
        entries[unit] = {int(l[2:],16):n for n,l in cases}
        parts += [f'void unit_{unit}(Cpu &c,std::uint32_t entry,std::uint32_t depth){{switch(entry){{\n',
                  ''.join(f'case {n}u:goto {l};\n' for n,l in cases),
                  'default:throw std::runtime_error("unexecuted prompt producer edge");}\n',body,'}\n']
    parts += ['}\nvoid prompt_witness_dispatch(ps2::Cpu &c,unsigned source){switch(source){\n']
    for source,unit,lo,_ in (*PRODUCERS, *EXTRA_FOOTERS):
        parts += [f'case 0x{source:x}:prompt_native::unit_{unit}(c,{entries[unit][lo]},0);return;\n']
    parts += ['default:throw std::runtime_error("unknown prompt source witness");}}\n',
              f'void prompt_witness_publish(ps2::Cpu &c){{prompt_native::unit_0071(c,{entries["0071"][0x2c55a8]},0);}}\n']
    output.write_text(output.read_text()+''.join(parts))
    return receipt


class PromptTests(unittest.TestCase):
    def test_certified_sources_and_native_consumers(self):
        if (shared.ELF is None or shared.GENERATED is None
                or not shared.ELF.is_file() or not shared.GENERATED.is_dir()):
            self.skipTest('retail ELF and text-stage AOT required for native prompt source witnesses')
        out=Path(os.environ['AGENT_OUT_DIR'])/'native-input-prompts';out.mkdir()
        (out/'source-receipt.json').write_text(json.dumps({'passed':False,'stage':'started'})+'\n')
        (out/'cpu-result.txt').write_text('NOT EXECUTED: source/compile checks pending\n')
        elf=shared.ELF.read_bytes()
        self.assertEqual(len(elf),9974324)
        self.assertEqual(hashlib.sha256(elf).hexdigest(),'2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15')
        segments=shared.comp.load_segments(elf)
        source_rows=[]
        for va,size,digest,producer in SOURCES:
            offsets=[off+va-base for off,base,n,_ in segments if base<=va and va+size<=base+n]
            self.assertEqual(len(offsets),1)
            off=offsets[0];raw=elf[off:off+size]
            self.assertEqual(shared.comp.guest_address(segments,off,size),va)
            self.assertEqual(hashlib.sha256(raw).hexdigest(),digest)
            self.assertEqual(raw[-1],0);self.assertNotIn(0,raw[:-1])
            source_rows.append(dict(va=f'{va:08x}',file_offset=f'{off:08x}',nul_bytes=size,sha256=digest,
                                    controls=re.findall(r'IM\d\d',raw[:-1].decode('cp932')),producer=f'{producer:08x}'))
        # Exercise the shipped source-bound package; its compilation has a
        # separate compiler gate and needs no private authoring workbook here.
        payload=shared.CANONICAL_UI.read_bytes()
        package=out/'ui.at1ui';package.write_bytes(payload)
        staged=out/'staged';shared.ins.instrument(shared.GENERATED,staged,shared.ELF,shared.ins.snapshot(shared.GENERATED,shared.ELF))
        slices=out/'prompt-slices.cpp';slice_hashes=add_producer_witnesses(staged,slices)
        project=shared.PROJECT
        modules=['native/at1_input_prompts.cpp','native/at1_input_prompts.hpp','tests/native_input_prompt_checks.hpp',
                 'tests/native_input_prompt_context_checks.hpp','tests/native_input_prompts_test.cpp','tests/test_native_input_prompts.py']
        hashes={p:hashlib.sha256((project/p).read_bytes()).hexdigest() for p in modules}
        exe=out/'prompt-cpu'
        heap=['-DUI_TEST_CORE_HAS_SHARED_HEAP'] if 'bool reserve_external_text_blob(' in (project/'native/at1_text_overlay.cpp').read_text() else []
        args=[*shlex.split(os.environ.get('CXX','g++')),'-std=c++20','-O1','-w','-ffunction-sections','-fdata-sections',*heap,'-DAT1_PROMPT_SOURCE_WITNESS',
              '-I',project/'native','-I',shared.RUNTIME,'-I',staged,project/'tests/native_input_prompts_test.cpp',
              project/'native/at1_font_raster.cpp',project/'native/at1_name_text.cpp',project/'native/at1_story_controls.cpp',
              project/'native/at1_input_prompts.cpp',slices,'-Wl,--gc-sections','-o',exe]
        shared.command(args)
        result=shared.subprocess.run([str(exe),str(shared.ELF),str(package)],capture_output=True,text=True,timeout=30)
        (out/'cpu-result.txt').write_text(result.stdout+result.stderr)
        self.assertEqual(result.returncode,0,result.stdout+result.stderr)
        self.assertEqual(result.stdout.count('PROMPT_CONTEXT '),len(SOURCES)-1)
        self.assertEqual(result.stdout.count('PROMPT_PRODUCER '),len(PRODUCERS))
        self.assertIn('PASS focused prompt contexts',result.stdout)

        # The installed campaign is compiled from this catalog. Pair it against
        # an otherwise identical package with only the Extra footers removed.
        authored = json.loads((project/'localization/ru-campaign/ui.targets.json').read_bytes())
        footer_ids = {f'SLPS_256.04:ui/cstr/{source-0xff000:08x}' for source, *_ in EXTRA_FOOTERS}
        self.assertLessEqual(footer_ids, authored['targets'].keys())
        campaign_package = out/'campaign-ui.at1ui'
        campaign_package.write_bytes(shared.comp.compile_package(elf, campaign.ui_catalog(elf, authored))[0])
        extra_result = shared.command([exe, shared.ELF, campaign_package, '--extra-footers'])
        self.assertEqual(extra_result.stdout.count('EXTRA_FOOTER '), len(EXTRA_FOOTERS))
        (out/'extra-footer-result.txt').write_text(extra_result.stdout+extra_result.stderr)
        control_authored = {**authored, 'targets': {k: v for k, v in authored['targets'].items() if k not in footer_ids}}
        control_package = out/'campaign-ui-no-extra-footers.at1ui'
        control_package.write_bytes(shared.comp.compile_package(elf, campaign.ui_catalog(elf, control_authored))[0])
        control_result = shared.subprocess.run([str(exe), str(shared.ELF), str(control_package), '--extra-footers'],
                                               capture_output=True, text=True, timeout=30)
        self.assertNotEqual(control_result.returncode,0)
        self.assertIn('missing Russian Extra footer',control_result.stderr)
        self.assertEqual(hashes,{p:hashlib.sha256((project/p).read_bytes()).hexdigest() for p in modules})
        # A bounded old-behavior control removes only the five later gameplay
        # rows. Existing help/shop/equipment must work before the new case fails.
        control=out/'old-six-contexts.cpp'
        code=(project/'native/at1_input_prompts.cpp').read_text()
        removed='|'.join(f'{source:x}' for source,*_ in SOURCES[-5:])
        code=re.sub(r'^    \{0x(?:'+removed+r'),[^\n]+\n','',code,flags=re.M)
        control.write_text(code)
        self.assertNotEqual(code,(project/'native/at1_input_prompts.cpp').read_text())
        control_args=list(args);control_args[control_args.index(project/'native/at1_input_prompts.cpp')]=control
        control_args[-1]=out/'old-prompt-cpu';shared.command(control_args)
        p=shared.subprocess.run([str(out/'old-prompt-cpu'),str(shared.ELF),str(package)],capture_output=True,text=True,timeout=30)
        self.assertNotEqual(p.returncode,0);self.assertIn('new source missing native measure scope',p.stderr)
        self.assertEqual(p.stdout.count('PROMPT_CONTEXT '),5)
        receipt=dict(format='at1-prompt-context-evidence-v1',sources=source_rows,module_sha256=hashes,
                     native_slices=slice_hashes,producer_witnesses=len(PRODUCERS),contexts=len(SOURCES),passed=True,
                     old_six_context_control=dict(returncode=p.returncode,expected_error=p.stderr.strip()),
                     limits='CPU-only controlled RAM/font/cache and native screen sink; no game/GPU/visible input')
        (out/'source-receipt.json').write_text(json.dumps(receipt,indent=2)+'\n')
        print(result.stdout+extra_result.stdout)


if __name__=='__main__':unittest.main()
