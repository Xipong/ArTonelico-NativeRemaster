"""Exact AOT transform + real host queue + presented-copy/native result CPU tests.
No window, game, SDL input, SDK installs, or modifications to private sources.
"""
from __future__ import annotations
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import pytest
from retail_test_inputs import private_path

ROOT = Path(__file__).resolve().parents[2]
RUNTIME = ROOT / 'upstream/runtime'
ELF = private_path('retail-files/SLPS_256.04', 'AT1_ELF')
GENERATED = private_path('generated/retail-2f0a3fe2-text-ascii', 'AT1_WIDE_GENERATED', 'AT1_GENERATED')


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


pointer = load('pointer_instrumenter', ROOT / 'tools/instrument_pointer_units.py')


@pytest.fixture
def actual():
    if ELF is None or GENERATED is None or not ELF.is_file() or not GENERATED.is_dir():
        pytest.skip('private exact-retail ELF/AOT unavailable')
    return GENERATED


def test_actual_transform_is_exact_bound_copy_and_preserves_all_native_paths(actual, tmp_path):
    before = pointer.read_inputs(actual)
    binding = pointer.snapshot(actual, ELF)
    out = tmp_path / 'instrumented'
    receipt = pointer.instrument(actual, out, ELF, binding)
    assert receipt['input'] == binding
    assert set(receipt['hooks']) == {'0011E870', '0018BDD0', '0018C0A8', '00195D74', '002BEE10'}
    assert receipt['instrumenter_sha256'] == pointer.sha(Path(pointer.__file__).read_bytes())
    after = pointer.read_inputs(out)
    changed = {n for n in before if before[n] != after[n]}
    assert changed == set(pointer.UNIT_SHA256)
    assert pointer.read_inputs(actual) == before
    for pc, (unit, _) in pointer.LABELS.items():
        assert f'L_{pc:08X}:\n' + pointer.call(pc) in after[unit].decode()
    # Undo JUST our edits: original include/label/budget/gotos/direct calls and
    # every instruction must be byte-identical, including all result paths.
    for name in changed:
        text = after[name].decode().removeprefix(pointer.INCLUDE)
        for pc, (owner, _) in pointer.LABELS.items():
            if owner == name:
                text = text.replace(pointer.call(pc), '')
        text = text.replace(
            f'    set32(c.r[15], {pointer.SESSION}.selector_pressed(c, {pointer.MUTABLE_RAM}, ld32((c.r[15].w[0] - 5584u))));\n',
            pointer.READ)
        assert text.encode() == before[name]
    assert json.loads((out / pointer.RECEIPT_NAME).read_text()) == receipt


@pytest.mark.parametrize('drift', ['elf', 'unit', 'duplicate', 'missing', 'first', 'operand', 'binding', 'reinstrument'])
def test_refuses_drift_before_creating_output(actual, tmp_path, drift):
    source = tmp_path / 'source'
    shutil.copytree(actual, source)
    binding = pointer.snapshot(source, ELF)
    elf = ELF
    if drift == 'elf':
        elf = tmp_path / 'wrong.elf'
        elf.write_bytes(b'not retail')
    elif drift == 'binding':
        (source / 'units.hpp').write_bytes((source / 'units.hpp').read_bytes() + b'// unbound\n')
    elif drift == 'reinstrument':
        first = tmp_path / 'first'
        pointer.instrument(source, first, ELF)
        source = first
    else:
        path = source / 'unit_0007.cpp'
        text = path.read_text()
        text = {
            'unit': lambda t: t + '// arbitrary complete-body drift\n',
            'duplicate': lambda t: t + '\nL_0018BDD0:\n',
            'missing': lambda t: t.replace('L_0011E830:', 'L_0011E831:'),
            'first': lambda t: t.replace('c.r[29].w[0] - 16u', 'c.r[29].w[0] - 32u', 1),
            'operand': lambda t: t.replace(pointer.READ_PREFIX+pointer.READ+pointer.AND,
                                            pointer.READ_PREFIX+pointer.READ+pointer.AND.replace('8192', '16384'), 1),
        }[drift](text)
        path.write_text(text)
    out = tmp_path / 'refused'
    with pytest.raises((ValueError, KeyError)):
        pointer.instrument(source, out, elf, binding)
    assert not out.exists()


def test_accepts_only_pinned_raw_or_text_unit_variants(actual, tmp_path):
    source = tmp_path / 'raw'
    source.mkdir()
    for name in [*pointer.UNIT_SHA256, 'units.hpp']:
        shutil.copy2(actual / name, source / name)
    path = source / 'unit_0025.cpp'
    raw = path.read_text().replace('#include "at1_text_overlay.hpp"\n', '')
    for pc in [0x195d74, 0x196014]:
        raw = raw.replace(f'    if (ps2::at1_text::observe(c, 0x{pc:08X}u)) return;\n', '')
    path.write_text(raw)
    assert pointer.sha(path.read_bytes()) in pointer.UNIT_SHA256[path.name]
    receipt = pointer.instrument(source, tmp_path / 'raw-hooked', ELF)
    assert set(receipt['hooks']) == set(pointer.snapshot(actual, ELF)['hooks'])


def test_paths_snapshot_and_cli_are_fresh_and_strict(actual, tmp_path):
    out = tmp_path / 'out'
    out.mkdir()
    with pytest.raises(ValueError, match='existing output'):
        pointer.instrument(actual, out, ELF)
    link = tmp_path / 'linked'
    link.symlink_to(actual, target_is_directory=True)
    with pytest.raises(ValueError, match='symlink'):
        pointer.instrument(link, tmp_path / 'not-created', ELF)
    with pytest.raises(ValueError, match='overlap'):
        pointer.instrument(actual, actual / 'nested-refused', ELF)
    binding = tmp_path / 'binding.json'
    command = [sys.executable, str(ROOT / 'tools/instrument_pointer_units.py')]
    subprocess.run([*command, 'snapshot', '--input', str(actual), '--elf', str(ELF), '--binding', str(binding)], check=True)
    subprocess.run([*command, 'apply', '--input', str(actual), '--elf', str(ELF), '--binding', str(binding),
                    '--output', str(tmp_path / 'cli')], check=True)
    binding.write_text('{"files":{},"files":{}}')
    with pytest.raises(ValueError, match='duplicate'):
        pointer.load_binding(binding)


def test_composes_after_real_fastboot_and_widescreen_fresh_stages(actual, tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(ROOT / 'tools'))
    import instrument_fastboot_units as fast
    import instrument_widescreen_units as wide
    first, second, final = (tmp_path / x for x in ['wide', 'fast', 'pointer'])
    fast.instrument(actual, first, ELF)
    wide.instrument(first, second, ELF, wide.snapshot(first, ELF))
    receipt = pointer.instrument(second, final, ELF)
    assert receipt['input']['files'] == {n: pointer.sha(b) for n, b in pointer.read_inputs(second).items()}
    for name in ['unit_0013.cpp', 'unit_0028.cpp', 'unit_0090.cpp']:
        assert (second / name).read_bytes() == (final / name).read_bytes()


MAIN = r'''
#include "at1_pointer_runtime.hpp"
#include "desktop_pointer.hpp"
#include <thread>
namespace ps2 { std::uint64_t test_frame=10; std::uint64_t frame_count(){return test_frame;} }
void hooked_setup(ps2::Cpu&,bool);
void hooked_reload(ps2::Cpu&);
void hooked_draw(ps2::Cpu&,bool);
using ps2::at1_pointer::session;
void copy_to_native(){std::memcpy(ps2::g_ram,ram.data(),ram.size());}
void start(ps2::Cpu &c) {
 fixture(); ram[D+1110]=0; copy_to_native();
 c.r[4].w[0]=D;c.r[5].w[0]=0;hooked_setup(c,false);
 ps2::g_ram[D+1110]=1; // original setup completion (not the tested draw/confirm)
}
void observe_at(ps2::Cpu &c,unsigned frame,bool via_goto=false) {
 ps2::test_frame=frame;c.r[16].w[0]=M;c.r[29].w[0]=SP;
 // Original bbox and epilogue saved registers: capture must happen BEFORE restore.
 ps2::st16(SP,0);ps2::st16(SP+2,0);ps2::st16(SP+4,190);ps2::st16(SP+6,25);
 ps2::st64(SP+16,0xabc);ps2::st64(SP+88,0x1234);
 hooked_draw(c,via_goto);check(c.r[16].w[0]==0xabc,"original epilogue preserved");
 check(session().has_choice_draw(),"source draw not captured");
}
void draw_at(ps2::Cpu &c,unsigned frame,bool via_goto=false) {
 observe_at(c,frame,via_goto);session().on_frame_submitted(frame);
}
bool present(unsigned frame,bool success=true) {
 bool result=false;
 std::thread render([&]{result=session().on_frame_presented(frame,success);});render.join();return result;
}
void click(unsigned frame,int row=2) {
 auto r=desktop_input::pointer_bridge().click(frame,110*65536/640,(245+row*26)*65536/448,false);
 check(r.owned&&r.generation!=0,"host transport did not admit the presented menu click");
 check(r.buttons==0,"scoped menu click leaked global buttons");
}
void selector(ps2::Cpu &c,unsigned native_word=0,unsigned q=M+28) {
 c.budget=1000000;c.r[4].w[0]=q;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;
 ps2::st32(0xadea30,native_word); native_confirm(c,0,0);
 check(ps2::ld32(0xadea30)==native_word,"global pressed word changed");
}
int main(){try {
 auto &r=session();ps2::Cpu c{};c.budget=1000000;
 auto &transport=desktop_input::pointer_bridge();
 // The host must publish a focused viewport before a menu surface can admit clicks.
 transport.publish_environment({true,true,false,1});
 check(r.bind_cold_boot(retail_sha256),"coldboot exact binding");r.set_modal_owner(true);
 start(c);auto gen=r.binding().generation;check(gen!=0,"new generation");
 c.r[4].w[0]=D;c.r[5].w[0]=0;hooked_setup(c,true);
 check(r.binding().generation==gen,"active repeat manufactured generation");
 draw_at(c,10,true);
 check(!transport.click(10,100,100,false).owned,"unpresented draw published early");
 // Draw for frame 11 changes geometry, and stack dies BEFORE frame 10 presents.
 ps2::st32(M+4,101);draw_at(c,11);ps2::st16(SP+4,300);
 check(present(10),"frame10 immutable copy not published");click(11);
 auto ram_before=ps2::ld16(M+1058);selector(c);
 check(c.r[2].w[0]!=1&&ps2::ld16(M+1058)==ram_before,"latest draw masqueraded as presented10");
 check(present(11),"frame11 snapshot lost");click(11);click(11,1);
 selector(c,0x4000|0x10); // competing controller cancel/navigation: original confirm wins
 check(c.r[2].w[0]==1&&ps2::ld16(M+1058)==2,"actual native selector did not accept clicked option");
 // Future presentation cannot re-arm this one-shot generation during a native yield.
 ps2::st32(M+4,100);draw_at(c,12);check(!present(12),"consumed generation re-published");
 selector(c);check(c.r[2].w[0]!=1,"second mouse pulse escaped expression scope");
 // Restore original accepted return and execute REAL EVD mapping + close hook.
 c.r[2].w[0]=1;c.r[17].w[0]=D;c.r[29].w[0]=SP;ps2::st64(SP+64,0x22222220);
 native_result(c,0,0);check(c.r[2].w[0]==2&&c.pc==0x22222220,"original EVD branch/result was replaced");
 check(!r.binding().generation,"native close did not invalidate binding");
 // New same-address lifetime is distinct; queued activation must not cross it.
 start(c);check(r.binding().generation>gen,"same-address ABA generation");
 draw_at(c,13);check(present(13),"new lifecycle publication");click(13);
 c.r[5].w[0]=D;hooked_reload(c);
 check(!r.binding().generation,"parser reload retained old lifetime");selector(c);
 check(c.r[2].w[0]!=1&&ps2::ld16(M+1058)==0,"reload queue survived");
 start(c);draw_at(c,14);check(present(14),"present14");click(14);
 draw_at(c,15);check(!present(15,false),"failed presentation accepted");selector(c);
 check(c.r[2].w[0]!=1,"failure kept clickable snapshot");
 // A later empty frame is NOT permission to reuse the last drawn menu.
 ps2::test_frame=16;r.on_frame_submitted(16);check(!present(16),"no-draw latest snapshot fallback");
 start(c);draw_at(c,17);check(present(17),"present17");
 r.set_modal_owner(false);
 transport.publish({desktop_input::SurfaceKind::menu,999,18,false,false});
 check(!present(18,false),"retired owner claimed presentation");
 auto other=transport.click(18,10,10,false);check(other.generation==999,"retired owner cleared another modal publisher");
 r.set_modal_owner(true);start(c);draw_at(c,19);check(present(19),"reacquired fresh draw");click(19);
 // Wrong Q must not steal the command; correct selector still consumes it once.
 const auto unchanged=ps2::ld16(M+1058);
 c.r[4].w[0]=M+30;auto operand=r.selector_pressed(c,{ps2::PS2_RAM,ps2::kRamSize},0x1234);
 check(operand==0x1234&&ps2::ld16(M+1058)==unchanged,"foreign selector consumed mouse");
 selector(c);check(c.r[2].w[0]==1,"matching selector lost queue");
 // RMB/outside cannot become fallback confirm; native controller remains real.
 start(c);draw_at(c,20);check(present(20),"present20");
 transport.click(20,500*65536/640,300*65536/448,false);selector(c);
 check(c.r[2].w[0]!=1&&ps2::ld16(M+1058)==0,"outside menu confirmed");
 transport.click(20,110*65536/640,297*65536/448,true);selector(c);
 check(c.r[2].w[0]!=1,"RMB confirmed");
 selector(c,0x4000);check(c.r[2].w[0]==2,"original native cancel route changed");
 // Native cancel still executes its original EVD cancellation cleanup/result.
 c.r[17].w[0]=D;c.r[29].w[0]=SP;ps2::st16(D+1108,7);ps2::st64(SP+64,0x22222220);
 native_result(c,0,0);check(c.r[2].w[0]==7&&!r.binding().generation,"native cancel cleanup/mapping changed");
 // Three in-flight copies with NONconsecutive IDs: no modulo-index aliasing.
 start(c);draw_at(c,21);draw_at(c,24);draw_at(c,27);
 check(present(21)&&present(24)&&present(27),"bounded frame mailbox lost nonconsecutive IDs");
 check(!present(24),"out-of-order presentation accepted");click(27);selector(c);
 check(c.r[2].w[0]==1,"stale completion revoked newer publication");
 start(c);draw_at(c,28);check(present(28),"present28");click(28);
 ps2::test_frame=31;selector(c);check(c.r[2].w[0]!=1&&ps2::ld16(M+1058)==0,"expired frame activation consumed");
 // Unknown active descriptors and negative-source groups cannot be adopted.
 c.r[5].w[0]=D;hooked_reload(c);c.r[4].w[0]=D;c.r[5].w[0]=0;hooked_setup(c,false);
 check(!r.binding().generation,"adopted active descriptor without setup boundary");
 for(unsigned group:{0xffffffffu,0xfffffffeu}) {
  ps2::g_ram[D+1110]=0;c.r[4].w[0]=D;c.r[5].w[0]=group;hooked_setup(c,false);
  check(!r.binding().generation,"non-EVD negative source admitted");
 }
 // Four pending copies exceed the real GS queue's bound; old IDs fail closed.
 start(c);draw_at(c,33);draw_at(c,36);draw_at(c,39);draw_at(c,42);
 check(!present(33)&&!present(42),"mailbox overrun reused another frame");
 draw_at(c,43);check(present(43),"fresh frame after overrun");
 // Modal arbitration can acquire a verified draw immediately PRE submission.
 r.set_modal_owner(false);observe_at(c,44);r.set_modal_owner(r.has_choice_draw());r.on_frame_submitted(44);
 check(present(44),"same-frame pre-submit arbitration lost fresh capture");
 ps2::test_frame=0x100000000ull;r.on_frame_submitted(ps2::test_frame);
 check(!present(45),"uint32 queue frame wrap retained publication");
 // Focus-loss/state-reset owner cancellation disables all old lifetime/mailbox state.
 r.cancel();check(!r.bind_cold_boot(retail_sha256),"cancelled process rebound");
 transport.publish({desktop_input::SurfaceKind::menu,1001,46,false,false});
 r.set_modal_owner(true);check(!present(46),"cancelled mailbox reactivated");
 check(transport.click(46,10,10,false).generation==1001,"cancelled callback cleared another owner");
 desktop_input::PointerBridge isolated;Runtime wrong(isolated);
 check(!wrong.bind_cold_boot("not boot hash"),"wrong ELF binding accepted");
 std::cout<<"transformed direct-label + immutable real-present handoff + scoped native operand/result PASS\n";
 return 0;
} catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''


def test_transformed_native_cpu_consumers_with_actual_threadsafe_host_transport(actual, tmp_path):
    cxx = os.environ.get('CXX') or shutil.which('clang++')
    if not cxx:
        pytest.skip('existing C++20 compiler unavailable')
    host = RUNTIME / 'host'
    include = RUNTIME / 'runtime/include'
    out = tmp_path / 'transformed'
    pointer.instrument(actual, out, ELF)
    old_test = load('old_pointer_fixture', ROOT / 'tests/input/test_native_pointer.py')
    harness = tmp_path / 'harness.cpp'
    harness.write_text(old_test.HARNESS[:old_test.HARNESS.index('int main()')] + MAIN)

    def part(name, lo, hi):
        text = (out / name).read_text()
        return text[text.index(f'L_{lo:08X}:'):text.index(f'L_{hi:08X}:')]

    def wrap(name, body):
        labels = set(re.findall(r'^(L_[0-9A-F]+):', body, re.M))
        missing = set(re.findall(r'goto (L_[0-9A-F]+);', body)) - labels
        traps = ''.join(f'{x}:throw std::runtime_error("unexpected native edge {x}");\n' for x in sorted(missing))
        body = re.sub(r'unit_00(?:07|11)\(', 'unselected_call(', body)
        return f'void {name}(Cpu&c,std::uint32_t entry,std::uint32_t depth){{\n{body}{traps}}}\n'

    # Native selector is the ACTUAL transformed function, not a mock returning 1.
    source = '#include "ps2/generated.hpp"\n#include "at1_pointer_runtime.hpp"\n#include <stdexcept>\nusing namespace ps2;\n'
    source += 'void unselected_call(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unexpected native call");}\n'
    source += wrap('native_confirm', part('unit_0007.cpp', 0x11e830, 0x11efbc))
    source += wrap('native_result', part('unit_0023.cpp', 0x18c03c, 0x18c0d4))
    # Source PRE hook + first real instruction. Both dispatch entry and intra-unit
    # goto run the same inserted label (never a dispatch-only interception).
    for name, pc, unit in [('hooked_setup', 0x18bdd0, 'unit_0022.cpp'), ('hooked_reload', 0x195d74, 'unit_0025.cpp')]:
        text = (out / unit).read_text()
        at = text.index(f'L_{pc:08X}:\n')
        body = text[at:].splitlines(keepends=True)[:4 if pc == 0x195d74 else 3]
        signature = '(Cpu&c,bool via_goto)' if name == 'hooked_setup' else '(Cpu&c)'
        prefix = f'if(via_goto) goto L_{pc:08X};\n' if name == 'hooked_setup' else ''
        # Existing text observer is not executed by this pointer-only harness.
        fragment = ''.join(body)
        fragment = re.sub(r'^    if \(ps2::at1_text::observe[^\n]+\n', '', fragment, flags=re.M)
        source += f'void {name}{signature}{{\n{prefix}{fragment}}}\n'
    source += 'void hooked_draw(Cpu&c,bool via_goto){if(via_goto) goto L_002BEE10;\n'
    source += part('unit_006F.cpp', 0x2bee10, 0x2bee40) + '}\n'
    slices = tmp_path / 'actual-transformed-slices.cpp'
    slices.write_text(source)
    binary = tmp_path / 'native-pointer-instrumented'
    command = [cxx, '-std=c++20', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-label', '-Wno-unused-parameter',
               '-pthread', '-DAT1_NATIVE', '-I'+str(ROOT / 'native'), '-I'+str(include), '-I'+str(host),
               str(ROOT / 'native/at1_pointer.cpp'), str(ROOT / 'native/at1_pointer_runtime.cpp'),
               str(harness), str(slices), '-o', str(binary)]
    built = subprocess.run(command, capture_output=True, text=True, timeout=120)
    assert built.returncode == 0, built.stderr
    ran = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)
    assert ran.returncode == 0, ran.stdout + ran.stderr
    assert 'scoped native operand/result PASS' in ran.stdout
