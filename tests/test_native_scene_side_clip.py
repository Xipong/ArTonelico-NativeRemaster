"""PLAYER widescreen transform -> original retail list/clip/emitter -> native GIF/GS.

No game launch, GPU or generated retail code in the checkout. Geometry and
resident texture metadata are controlled before the original list draw.
"""
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[1]
RT = ROOT / 'upstream/runtime/runtime'
sys.path.insert(0, str(ROOT / 'tools'))
import instrument_fastboot_units as fastboot  # pyright: ignore[reportMissingImports]
import instrument_text_units as text  # pyright: ignore[reportMissingImports]
import instrument_widescreen_units as wide  # pyright: ignore[reportMissingImports]


def body(text, lo, hi):
    return text[text.index(f'L_{lo:08X}:\n'):text.index(f'L_{hi:08X}:\n')]


def generate_slice(number, text, ranges, stubs=(), name=None):
    entries = dict(re.findall(r'^    case (\d+u): goto (L_[0-9A-F]+);$', text, re.M))
    source = '\nstd::abort();\n'.join(body(text, lo, hi) for lo, hi in ranges)
    labels = set(re.findall(r'^(L_[0-9A-F]+):', source, re.M))
    switches = ''.join(f'case {i}: goto {label};\n' for i, label in entries.items() if label in labels)
    outgoing = set(re.findall(r'goto (L_[0-9A-F]+);', source)) - labels
    assert not outgoing, (number, outgoing)
    return (f'void {name or "unit_" + number}(Cpu &c, unsigned entry, unsigned depth) {{\nswitch (entry) {{\n'
            + switches + ''.join(stubs) + 'default: std::abort();}\n' + source + '\nstd::abort();\n}\n')


def test_budget_projection_resume_registration_is_exact():
    # Generated table fixture: authentic existing labels, direct case IDs,
    # one unserviced projection continuation. No retail data required.
    base = 0x154000
    pc = wide.SCENE_CLIP_PROJECTION_PC
    idx = (pc - base) // 4
    values = [0] * 4096
    values[0] = 1
    values[0x123] = 2
    def fixture(values, existing=False):
        return ('const std::uint16_t entries_0015[4096] = {\n    ' + ','.join(map(str, values)) + ',\n};\n'
                'void unit_0015(Cpu &c, std::uint32_t entry, std::uint32_t depth) {\n'
                'dispatch_entry:\n    switch (entry) {\n'
                '    case 1u: goto L_00154000;\n'
                '    case 2u: goto L_0015448C;\n' +
                ('    case 3u: goto L_00157AA8;\n' if existing else '') +
                '    default: bad_entry(c, 0x00154000u); return;\n    }\n'
                'L_00154000:\nL_0015448C:\nL_00157AA8:\n}')
    original = fixture(values)
    with pytest.raises(ValueError, match='entry absent'):
        wide.scene_clip_projection_entry(original)
    bound, entry = wide.scene_clip_projection_entry(original, register=True)
    values[idx] = 3
    assert entry == 3 and bound == fixture(values, True)
    assert wide.scene_clip_projection_entry(bound, register=True) == (bound, 3)
    with pytest.raises(ValueError, match='dispatch drift'):
        wide.scene_clip_projection_entry(bound.replace('case 3u: goto L_00157AA8;',
                                                        'case 3u: goto L_0015448C;'), register=True)
    with pytest.raises(ValueError, match='dispatch drift'):
        wide.scene_clip_projection_entry(bound.replace('L_00157AA8:\n', ''), register=True)
    with pytest.raises(ValueError, match='dispatch drift'):
        wide.scene_clip_projection_entry(bound.replace('L_0015448C','L_0015448D'), register=True)


def test_budget_projection_hook_services_scheduler_before_writer(tmp_path):
    # Compile the exact generated yield expression, not a rewritten branch.
    # Its caller has already completed the memory-isolated clip and charged
    # the real Cpu. No packet may precede the scheduler; ordinary dispatch
    # at the newly bound projection label must not charge the clip twice.
    code = r"""
#include <cassert>
#include <cstdint>
#include "at1_widescreen.hpp"
using namespace ps2;
unsigned writes=0, preempts=0;
bool unwind=false;
bool preempt(Cpu &c) {
    assert(c.budget<0 && writes==0);
    ++preempts;
    if(unwind)return true;
    c.budget=200;
    return false;
}
void execute(Cpu &c, unsigned pc) {
    if(pc!=0x00157AA8u) {
        // Charge an already completed private replay once.
        std::int32_t charged=0;
        namespace sc=at1_widescreen::scene_cull;
        assert(sc::charged_clip_budget(c.budget,sc::clip_replay_cycle_limit-64,charged));
        c.budget=charged;
""" + wide.SCENE_CLIP_BUDGET_YIELD + r"""
    }
    ++writes; c.budget-=8;
}
int main() {
    for(int initial:{-1,0,1,63,64,65}) for(bool suspend:{false,true}) {
        Cpu c{}; c.budget=initial; unwind=suspend; writes=preempts=0;
        execute(c,0x00157A30u);
        if(initial<64 && suspend) {
            assert(writes==0 && preempts==1 && c.budget==initial-64 &&
                   c.pc==(0x00157AA8u|kUnwind));
            c.budget=200; // scheduler refill; real dispatcher consumes kUnwind
            execute(c,c.pc&~kUnwind);
            assert(writes==1 && preempts==1 && c.budget==192);
        } else if(initial<64) {
            assert(writes==1 && preempts==1 && c.budget==192);
        } else {
            assert(writes==1 && !preempts && c.budget==initial-72);
        }
    }
}
"""
    source=tmp_path/'projection-budget.cpp'
    binary=tmp_path/'projection-budget'
    source.write_text(code)
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20', '-mavx2',
                    '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined', '-fno-sanitize-recover=all',
                    '-I'+str(RT/'include'), str(source), '-o', str(binary)],check=True,timeout=45)
    subprocess.run([str(binary)],check=True,timeout=5)


def test_retail_scene_polygon_side_clip(tmp_path):
    seed = os.environ.get('AT1_WIDE_GENERATED')
    raw = os.environ.get('AT1_GENERATED')
    elf = Path(os.environ.get('AT1_ELF', ROOT / 'game-data/boot.elf'))
    if not (seed or raw) or not elf.is_file():
        pytest.skip('exact retail AT1_ELF and raw AT1_GENERATED (or bound AT1_WIDE_GENERATED) required')
    if seed:
        seed = Path(seed)
    else:
        seed = tmp_path / 'text'
        text.instrument(raw, seed, elf, text.snapshot(raw, elf))
    initial = wide.read_inputs(seed)
    # Reuse the private source receipt, not an ad-hoc snapshot blessing bytes.
    predecessor = json.loads(initial['at1-text-instrumentation.json'])
    assert predecessor['files'] == {n: wide.sha(data) for n, data in initial.items()
                                    if n != 'at1-text-instrumentation.json'}
    assert wide.elf_binding(elf)['sha256'] == wide.ELF_SHA256

    prepared = tmp_path / 'fastboot'
    fastboot.instrument(seed, prepared, elf)
    selected = wide.read_inputs(prepared)
    bound = wide.snapshot(prepared, elf)
    result = tmp_path / 'wide'
    emitted = wide.instrument(prepared, result, elf, bound)
    assert emitted['hooks']['00157A30']['resume_on_accept'] == '00157AA8'
    for unit in wide.SCENE_CLIP_UNITS:
        with pytest.raises(ValueError, match='pinned scene side clip unit drift'):
            wide.scene_clip_transform({**selected, unit: selected[unit] + b'// not the exact predecessor\n'})

    base = selected[wide.SCENE_CLIP_OWNER].decode()
    native = (result / wide.SCENE_CLIP_OWNER).read_text()
    assert emitted['files'][wide.SCENE_CLIP_OWNER] == wide.sha(native.encode())
    assert 'finish_scene_side_clip' not in native
    assert native.count(wide.SCENE_CLIP_BUDGET_YIELD) == 1
    _, projection_entry = wide.scene_clip_projection_entry(native)
    assert emitted['hooks']['00157A30']['budget_resume_entry'] == projection_entry
    projection = body(native, 0x157aa8, 0x157d28)
    assert (body(base, 0x154e90, 0x155170) == body(native, 0x154e90, 0x155170) and
            body(base, 0x157aa8, 0x157d28) == projection)
    assert hashlib.sha256(body(base, 0x157960, 0x157d28).encode()).hexdigest() == (
        '75a724496b5181b7e7747e9c075497d9c2c77b3732c5064d9bb5883f02858fa5')
    starts = native.index('// Bounded scene replay,')
    helpers = native[starts:native.index('void unit_0015(Cpu &', starts)]
    # Do not mistake the emitted private replay labels for original labels
    # when extracting the unchanged dispatcher and original emitter.
    native = native[:starts] + native[starts+len(helpers):]
    out = [f'constexpr unsigned scene_projection_entry = {projection_entry}u;\n', helpers]
    out += [generate_slice('0015', native, [(0x154e90,0x155170), (0x157960,0x157d28)],
                           stubs=['case 0x10000u: return original_unit_0015(c,230u,depth);\n'])]
    out += [generate_slice('0015', base, [(0x157960,0x157d28)], name='original_unit_0015')]
    clip = selected['unit_0016.cpp'].decode()
    # Adapt the harness's choice of control vs PLAYER at the one direct call;
    # the generated retail dispatch entry, all arguments and delays stay live.
    anchor = 'unit_0015(c, 230u, depth + 1u)'
    assert clip.count(anchor) == 1
    clip = clip.replace(anchor, 'unit_0015(c, use_original ? 0x10000u : 230u, depth + 1u)')
    out += [generate_slice('0016', clip, [(0x15884c,0x158b58), (0x15b730,0x15b7f8)], stubs=[
        'case 67u: case 115u: case 151u: return finish_list_setup(c,entry);\n'])]
    out += [generate_slice('0090', selected['unit_0090.cpp'].decode(), [(0x341cd8,0x341d00)])]
    out += [generate_slice('0001', initial['unit_0001.cpp'].decode(), [(0x10694c,0x106a0c)])]
    assert wide.sha(initial['unit_0003.cpp']) == wide.COMPOSITION_UNITS['unit_0003.cpp']
    out += [generate_slice('0003', initial['unit_0003.cpp'].decode(), [(0x10d908,0x10d980), (0x10e194,0x10e264)],
                           stubs=['case 92u: case 108u: return resolve_material(c,entry);\n'])]
    (tmp_path / 'scene_side_clip.inc').write_text(''.join(out))
    binary = tmp_path / 'scene-side-clip'
    cxx = shlex.split(os.environ.get('AT1_VISIBILITY_CXX', 'g++'))
    subprocess.run([*cxx, '-std=c++20', '-mavx2', '-O1', '-g', '-DPS2_GPU',
                    '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-no-pie',
                    '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
                    *['-I'+str(p) for p in (tmp_path, RT/'include', RT/'src', ROOT/'native')],
                    str(ROOT/'tests/native_scene_side_clip.cpp'), str(RT/'src/gs/gs.cpp'),
                    str(RT/'src/gs/gif.cpp'), str(RT/'src/at1_widescreen.cpp'), '-o', str(binary)],
                   check=True, timeout=120)
    subprocess.run([str(binary), str(elf)], check=True, timeout=30,
                   env=dict(os.environ, ASAN_OPTIONS='detect_leaks=0:halt_on_error=1'))


def test_wide_refusal_audit_keeps_ingress_and_target_distinct(tmp_path):
    hw = (RT / 'src/gs/gpu/hwdraw.cpp').read_text()
    batch = hw[hw.index('void scene_batch('):hw.index('ScenePicture scene_picture(')]
    ingress = batch[batch.index('    bool same = SC.valid'):batch.index('    Rect view, bounds;')]
    owner = batch[batch.index('    if (b.wide_only && (!SC.widescreen || !same || !SC.gen))'):
                  batch.index('    Look fringe_look;')]
    # For the audit-only fixture use the same reporting/refusal branch,
    # not the live ownership state machine exercised by other tests.
    ingress += owner + '\n    const auto refuse = [&](const char *reason) { audit_wide(WideRefusal::scene,reason); scene_refuse(reason); };\n'
    reporter = hw[hw.index('void scene_audit_wide_refusal('):
                  hw.index('static std::array<std::uint32_t,5> fringe_target_of(')]
    source = tmp_path / 'wide-audit.cpp'
    source.write_text(r'''
#include "hwdraw.hpp"
#include <cassert>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <bit>
namespace ps2::gs::gpu::hw {
namespace live {
struct Gen { std::uint64_t id = 9; };
struct State {
    bool on = true, valid = false, depth = true, widescreen = true;
    std::uint32_t width = 2560, height = 1440, logical_w = 640, logical_h = 448;
    std::uint32_t fbp = 0, fbw = 10, fpsm = 1, zbp = 0x200, zpsm = 0x31;
    std::uint64_t boundary = 71;
    Gen *gen = nullptr;
} SC;
struct { std::uint32_t at = 400; } LV;
}
float f(std::uint32_t word) { return std::bit_cast<float>(word); }
bool scene_full_x_scissor(std::uint32_t sc) { return sc == 639u << 16; }
float scene_project_x(float px) { return 80 + px * .75f; }
void scene_refuse(const char *) { live::SC.valid = false; }
''' + reporter + '\nvoid intake(const SceneBatch &b,bool material_refused) {\nusing namespace live;\n' +
        ingress + r'''
    if (material_refused) refuse("mipmaps");
}
void witness() {
    using namespace live;
    SceneBatch b{};
    b.wide_only = true;
    b.fbp=0x1180; b.fbw=10; b.fpsm=1; b.zbp=0x200; b.zpsm=0x31; b.frame=72;
    intake(b,false); // ordinary mode does not log
    b.audit_wide=true;
    intake(b,false); // before the working target opens
    intake(b,false); // same ingress and same stage must not flood the audit
    Gen g;
    SC.gen=&g; SC.valid=true; SC.fbp=b.fbp; ++LV.at;
    intake(b,false); // accepted after clear; not a refusal
    assert(SC.valid);
    intake(b,true); // same attached target, different rejection stage
    assert(!SC.valid);
    ++b.frame;
    SC.valid=true; SC.fbp=0;
    intake(b,false); // a different bank must leave the working target alone
    assert(SC.valid && SC.fbp==0);
    std::uint32_t s[40]{}, r[28]{};
    s[2]=10; s[3]=1;
    const char *why=nullptr;
    assert(!scene_unclipped_visible(s,r,0,&why));
    scene_audit_wide_refusal(WideRefusal::visibility,why,b.frame,LV.at,{0,10,1,0x200,0x31});
}
}
int main() { ps2::gs::gpu::hw::witness(); }
''')
    binary = tmp_path / 'wide-audit'
    wgpu = Path(os.environ.get('AT1_WGPU_ROOT', ROOT / 'tests/vendor/wgpu-native')) / 'include'
    subprocess.run([*shlex.split(os.environ.get('CXX', 'g++')), '-std=c++20',
                    '-I' + str(wgpu), '-I' + str(RT / 'include'),
                    '-I' + str(RT / 'src/gs/gpu'), str(source), '-o', str(binary)],
                   check=True, timeout=45)
    result = subprocess.run([str(binary)], capture_output=True, text=True, check=True, timeout=10)
    lines = result.stderr.splitlines()
    assert len(lines) == 4, lines
    assert 'ingress=72 command=400 stage=owner reason=target not open' in lines[0]
    assert 'requested=1180/10/01,200/31 working=0/10/01,200/31' in lines[0]
    assert 'valid=0 wide=1 depth=1 gen=0 boundary=71' in lines[0]
    assert 'ingress=72 command=401 stage=scene reason=mipmaps' in lines[1]
    assert 'working=1180/10/01,200/31 valid=1 wide=1 depth=1 gen=9 boundary=71' in lines[1]
    assert 'ingress=73 command=401 stage=owner reason=color target mismatch' in lines[2]
    assert 'stage=visibility reason=non-full horizontal scissor' in lines[3]



def test_native_attachment_nonwriters_are_classified_before_material(tmp_path):
    """Compile the real admission functions without WGPU or retail data."""
    hw = (RT / 'src/gs/gpu/hwdraw.cpp').read_text()
    start = hw.index('struct SceneWrites {')
    end = hw.index('\nvoid scene_batch(', start)
    code = r'''
#include <cassert>
#include <cstdint>
#include <array>
#include <bit>
#include <cmath>
constexpr unsigned kPrimWords=28,kSetupWords=40;
struct SceneBatch {
    const std::uint32_t *prims;
    std::uint32_t prim_count;
    const std::uint32_t *setups;
    std::uint32_t setup_count;
};
''' + hw[start:end] + r'''
int main() {
    constexpr unsigned zte=512,zmsk=32,ate=64,date=128;
    std::array<std::uint32_t,40> s{};
    for(unsigned fmt:{0u,1u})
    for(unsigned mask:{0u,0x00ffffffu,0xff000000u,~0u})
    for(unsigned z:{0u,zte,zte|zmsk})
    for(unsigned alpha=0;alpha<4;++alpha) {
        s[3]=fmt;s[4]=mask;s[0]=z|ate;s[7]=0x200u|(alpha<<4); // ZTST GEQUAL, ATST NEVER
        const bool rgb_or_fb=alpha==1 || alpha==3;
        const auto color_mask=fmt || alpha==3 ? 0xffffffu : ~0u;
        const bool color_changes=rgb_or_fb && (mask&color_mask)!=color_mask;
        const bool z_changes=alpha==2 && z==zte;
        const auto access=scene_attachment_writes(s.data());
        assert(access.valid && access.color==color_changes && access.depth==z_changes);
        assert(access.needs_depth==(z_changes || (color_changes && (z&zte))));
        assert(scene_no_attachment_write(s.data())==(!color_changes&&!z_changes));
        s[0]=z;s[7]=0x200u; // ordinary alpha pass
        const auto full=fmt?0xffffffu:~0u;
        assert(scene_no_attachment_write(s.data())==(z!=zte&&(mask&full)==full));
    }
    s={};s[3]=1;s[0]=date|zte;
    assert(scene_no_attachment_write(s.data()));
    s[3]=0;assert(scene_no_attachment_write(s.data())); // ZTST NEVER
    s[7]=0x200;assert(!scene_no_attachment_write(s.data()));
    s[3]=2;assert(!scene_no_attachment_write(s.data())); // unproved format
    std::array<std::uint32_t,80> setups{};
    std::array<std::uint32_t,56> shapes{};
    shapes[28]=1;setups[3]=setups[43]=1;
    setups[4]=setups[44]=0xffffffu;
    SceneBatch batch{shapes.data(),2,setups.data(),2};
    assert(!scene_batch_writes(batch).any() && !scene_batch_writes(batch).needs_depth);
    setups[40]=zte;setups[47]=0x200; // real Z writer
    assert(!scene_batch_writes(batch).color && scene_batch_writes(batch).depth);
    assert(scene_batch_writes(batch).needs_depth);
    setups[40]=zte|zmsk;assert(!scene_batch_writes(batch).any() && !scene_batch_writes(batch).needs_depth);
    setups[44]=0;assert(scene_batch_writes(batch).color && scene_batch_writes(batch).needs_depth);
    setups[47]=0x100;assert(!scene_batch_writes(batch).needs_depth);
    shapes[28]=2;
    const auto malformed=scene_batch_writes(batch);
    assert(malformed.any() && malformed.needs_depth && !malformed.valid);
    // A malformed trailing index must also refuse a mixed RGB/Z batch.
    shapes[28]=1;setups[0]=zte;setups[7]=0x100u;setups[4]=0;
    setups[40]=zte;setups[47]=0x100u;
    assert(scene_batch_writes(batch).color && scene_batch_writes(batch).depth);
    shapes[28]=2;assert(!scene_batch_writes(batch).valid);
    shapes={};s={};s[0]=zte;s[3]=1;s[4]=0xffffffu;s[6]=0x3a;
    s[7]=0x100u;s[10]=639u<<16;s[11]=447u<<16;s[23]=65535u;
    shapes[1]=1;shapes[6]=std::bit_cast<unsigned>(640.f);
    shapes[7]=std::bit_cast<unsigned>(448.f);
    const auto seed=[&]{return scene_full_depth_seed(shapes.data(),s.data(),640,448);};
    assert(seed());
    for(unsigned forbidden:{2u,4u,8u,32u,64u,128u,1024u}) {
        s[0]=zte|forbidden;assert(!seed());
    }
    s[0]=zte;
    s[7]=0x200u;assert(!seed());s[7]=0x100u;
    s[7]|=2u<<28;assert(!seed());s[7]=0x100u;
    s[6]=0x30;assert(!seed());s[6]=0x3a;
    s[11]=446u<<16;assert(!seed());s[11]=447u<<16;
    shapes[24]=65536;assert(!seed());shapes[24]=0;
    shapes[6]=std::bit_cast<unsigned>(639.f);assert(!seed());
}
'''
    source=tmp_path/'attachment-writes.cpp'
    binary=tmp_path/'attachment-writes'
    source.write_text(code)
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20',
                    '-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all',str(source),'-o',str(binary)],check=True,timeout=45)
    subprocess.run([str(binary)],check=True,timeout=5)
    body=hw[hw.index('void scene_batch('):hw.index('ScenePicture scene_picture(')]
    assert body.index('!effects.any()') < body.index('bool same = SC.valid')
    assert body.index('!source_access.valid') < body.index('bool same = SC.valid')
    assert 'scene_batch_uses_depth' not in hw
    assert body.index('ordinary && scene_no_attachment_write(s)') < body.index('Look l = classify_scene(s, decodable_of(s))')


def test_retained_bank_depth_authority(tmp_path):
    """Compile the real native bank eligibility/depth publication policy."""
    hw = (RT / 'src/gs/gpu/hwdraw.cpp').read_text()
    depth = hw[hw.index('template<class Owner>\nbool same_depth_layout('):
               hw.index('// Handles index the still-mutable scene recording')]
    target = hw[hw.index('static live::DeferredScene *scene_retained_target('):
                hw.index('static bool scene_resume_retained(')]
    code = r'''
#include <cassert>
#include <cstdint>
#include <array>
#include <bitset>
#include <memory>
using Pg=std::bitset<512>;
struct SceneColorTarget {
    std::uint32_t bp,bw,psm;
    bool operator==(const SceneColorTarget &) const=default;
};
namespace live {
struct Gen {
    int w=1280,h=720;
    unsigned logical_w=640,logical_h=448,scale=1;
    std::shared_ptr<int> depth_owner;
    void *depth_view=reinterpret_cast<void *>(1);
};
struct DeferredScene {
    std::unique_ptr<Gen> gen;
    Pg color_pages,depth_pages;
    bool depth=false,awaiting_source=false;
    std::uint64_t boundary=0;
    unsigned fbp=0,fbw=10,fpsm=1,zbp=0x2300,zpsm=0x3a;
    bool owned() const { return boundary||awaiting_source; }
} SD,SD2;
struct Scene {
    std::unique_ptr<Gen> gen;
    Pg color_pages,depth_pages;
    bool valid=true,depth=true,widescreen=true;
    unsigned width=1280,height=720,logical_w=640,logical_h=448;
    unsigned fbp=0x1180,fbw=10,fpsm=1,zbp=0x2300,zpsm=0x3a;
    Gen *selection=nullptr;
} SC;
struct {
    struct { unsigned scale=1; } ctx;
    bool fringe_prepared=false;
    unsigned cursor=0;
} LV;
auto retained_scenes(){return std::array{&SD,&SD2};}
''' + depth + '\n} // namespace live\n' + target + r'''
int main(){
    using namespace live;
    auto z=std::make_shared<int>(1);
    SC.gen=std::make_unique<Gen>();SC.gen->depth_owner=z;
    SC.color_pages.set(100);SC.depth_pages.set(280);
    SD.gen=std::make_unique<Gen>();SD.gen->depth_owner=z;
    SD.color_pages.set(0);SD.depth_pages=SC.depth_pages;
    SD.awaiting_source=true;
    const SceneColorTarget a{0,10,1};
    assert(scene_retained_target(a,0x2300,0x3a,false)==&SD);
    assert(!scene_retained_target(a,0x2300,0x3a,true));
    publish_shared_depth();
    assert(SD.depth && scene_retained_target(a,0x2300,0x3a,true)==&SD);
    Pg write;write.set(280);invalidate_retained_depth(write);
    assert(!SD.depth && SD.owned());
    assert(!scene_retained_target(a,0x2300,0x3a,true));
    assert(scene_retained_target(a,0x2300,0x3a,false)==&SD);
    SC.valid=false;publish_shared_depth();assert(!SD.depth);
    SC.valid=true;SC.depth=false;publish_shared_depth();assert(!SD.depth);
    SC.depth=true;
    SD.gen->depth_owner=std::make_shared<int>(1);
    publish_shared_depth();assert(!SD.depth);
    SD.gen->depth_owner=z;SD.zbp=0x2400;
    publish_shared_depth();assert(!SD.depth);
    SD.zbp=0x2300;SD.depth_pages.set(281);
    publish_shared_depth();assert(!SD.depth);
    SD.depth_pages=SC.depth_pages;publish_shared_depth();
    assert(SD.depth);
    assert(!scene_retained_target(a,0x2400,0x3a,true));
    assert(!scene_retained_target(a,0x2300,0x31,true));
    assert(!scene_retained_target({0,9,1},0x2300,0x3a,true));
    assert(!scene_retained_target({0,10,0},0x2300,0x3a,true));
    SD.gen->w=1281;assert(!scene_retained_target(a,0x2300,0x3a,true));SD.gen->w=1280;
    LV.ctx.scale=2;assert(!scene_retained_target(a,0x2300,0x3a,true));LV.ctx.scale=1;
    SD.color_pages.set(100);assert(!scene_retained_target(a,0x2300,0x3a,true));SD.color_pages.reset(100);
    SC.color_pages.set(280);assert(!scene_retained_target(a,0x2300,0x3a,true));SC.color_pages.reset(280);
    SC.selection=SC.gen.get();assert(!scene_retained_target(a,0x2300,0x3a,true));SC.selection=nullptr;
    LV.cursor=1;assert(!scene_retained_target(a,0x2300,0x3a,true));LV.cursor=0;
    LV.fringe_prepared=true;assert(!scene_retained_target(a,0x2300,0x3a,true));LV.fringe_prepared=false;
    SC.widescreen=false;assert(!scene_retained_target(a,0x2300,0x3a,true));SC.widescreen=true;
    SD.awaiting_source=false;assert(!scene_retained_target(a,0x2300,0x3a,true));
    SD.boundary=7;assert(scene_retained_target(a,0x2300,0x3a,true)==&SD);
    write.reset();write.set(1);invalidate_retained_depth(write);assert(SD.depth);
    write.set(280);invalidate_retained_depth(write);assert(!SD.depth&&SD.owned());
}
'''
    source=tmp_path/'retained-bank.cpp'
    binary=tmp_path/'retained-bank'
    source.write_text(code)
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20',
                    '-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all',str(source),'-o',str(binary)],check=True,timeout=45)
    subprocess.run([str(binary)],check=True,timeout=5)
