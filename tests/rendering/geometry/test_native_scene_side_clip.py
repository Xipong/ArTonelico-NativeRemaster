"""Existing renderer attachment and retained depth ownership checks."""
import os
from pathlib import Path
import shlex
import subprocess

ROOT=Path(__file__).resolve().parents[3]
RT=ROOT/"upstream/runtime/runtime"


def test_native_attachment_nonwriters_are_classified_before_material(tmp_path):
    """Compile the real admission functions without WGPU or retail data."""
    hw = (RT / 'src/gs/gpu/hwdraw.cpp').read_text()
    start = hw.index('struct SceneWrites {')
    backdrop = hw.index('static bool scene_full_ct32_backdrop(', start)
    end = hw.index('\n}', backdrop) + 2
    scissor_start = hw.index('bool scene_full_x_scissor(')
    scissor_end = hw.index('\n}', scissor_start) + 2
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
namespace live {
struct DepthOwner { void *texture{}, *view{}, *integer{}, *integer_view{}; };
struct Gen {
    int scale{},w{},h{};
    unsigned logical_w{},logical_h{};
    void *color{},*color_view{},*depth{},*depth_view{};
    DepthOwner *depth_owner{};
};
struct Geometry {
    unsigned fbp{},fbw{},fpsm{},zbp{},zpsm{},width{},height{},logical_w{},logical_h{};
    bool depth{};
} SC;
}
using live::SC;
float f(std::uint32_t bits) {return std::bit_cast<float>(bits);}
''' + hw[scissor_start:scissor_end] + hw[start:end] + r'''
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
    // The old depth-only seed was removed. The replacement is a paired
    // CT32/Z32 backdrop and additionally validates live attachment ownership.
    int color{},color_view{},depth{},depth_view{},integer{},integer_view{};
    live::DepthOwner owner{&depth,&depth_view,&integer,&integer_view};
    SC={12,10,0,24,0x30,1920,1080,640,448,true};
    live::Gen gen{1,1920,1080,640,448,&color,&color_view,&depth,&depth_view,&owner};
    shapes={};s={};s[0]=zte|2048u;s[1]=12;s[2]=10;s[5]=24;s[6]=0x30;
    s[7]=0x100u;s[10]=639u<<16;s[11]=447u<<16;
    shapes[1]=1;shapes[6]=std::bit_cast<unsigned>(640.f);
    shapes[7]=std::bit_cast<unsigned>(448.f);
    const auto seed=[&]{return scene_full_ct32_backdrop(gen,shapes.data(),s.data());};
    assert(seed());
    for(unsigned forbidden:{2u,4u,8u,32u,64u,128u,1024u}) {
        s[0]=(zte|2048u)|forbidden;assert(!seed());
    }
    s[0]=zte;assert(!seed());s[0]=zte|2048u;
    s[7]=0x200u;assert(!seed());s[7]=0x100u;
    s[7]|=2u<<28;assert(!seed());s[7]=0x100u;
    s[6]=0x3a;assert(!seed());s[6]=0x30;
    s[11]=446u<<16;assert(!seed());s[11]=447u<<16;
    s[4]=0xffffffu;assert(!seed());s[4]=0;
    gen.depth=&color;assert(!seed());gen.depth=&depth;
    owner.integer_view=nullptr;assert(!seed());owner.integer_view=&integer_view;
    gen.w=1919;assert(!seed());gen.w=1920;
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
    assert body.index('!effects.any()') < body.index('scene_bind_target(b)')
    assert body.index('!source_access.valid') < body.index('scene_bind_target(b)')
    assert 'scene_batch_uses_depth' not in hw
    assert body.index('ordinary && scene_no_attachment_write(s)') < body.index('classify(s, decodable_of(s))')


def test_resuming_bank_keeps_evicted_attachment_until_submission(tmp_path):
    """The old color bank can still be the source of an ordered GPU copy."""
    hw = (RT / 'src/gs/gpu/hwdraw.cpp').read_text()
    start = hw.index('static bool scene_resume_retained(')
    resume = hw[start:hw.index('\n}', start)+2]
    swap = next(line for line in hw.splitlines() if 'SC.gen.swap(slot->gen)' in line)
    code = r'''
#include <cassert>
#include <cstdint>
#include <memory>
#include <vector>
#include "at1_dialogue_scene.hpp"
namespace live {
struct Gen {
    Gen(unsigned n, bool &alive) : id(n), alive(alive) { alive=true; }
    ~Gen() { alive=false; }
    unsigned id,w=458,h=458,logical_w=256,logical_h=256;
    bool &alive, widescreen=false;
    float x_scale=1.f;
    at1::dialogue_scene::Receipt dialogue_paint;
    struct PortraitPaint {
        at1::dialogue_scene::PortraitLink link;
        at1::ui_coordinates::DisplayMetrics display;
    };
    std::array<PortraitPaint,2> portrait_paint;
};
struct DeferredScene {
    std::unique_ptr<Gen> gen;
    unsigned fbp{},fbw{},fpsm{},zbp{},zpsm{},width{},height{},logical_w{},logical_h{};
    unsigned color_pages{},depth_pages{},boundary{},triangles{},sprites{},canvases{},ct16_effects{},rgba8_draws{};
    float x_scale{};
    bool valid{},depth{},widescreen{},non_movie_source{},wide_clear{},prepared_back_bank{},title_open{};
    bool classic_title{},title_fresh{},title_unshown{},classic_overwrite{};
    unsigned feedback_apron{};
    void invalidate() { valid=false; }
} SC, same_color_bank;
struct { std::vector<std::unique_ptr<Gen>> retired; unsigned long long fringe_lifetime{}; } LV;
struct Group {
    unsigned count{},gen{},target{};
    bool retained{};
};
struct { std::vector<Group> groups; } scene_portraits;
struct { std::vector<Group> groups; void discard_unsealed_picture() {} } scene_party;
enum class PortraitDiscard { Current };
void scene_portrait_discard(PortraitDiscard) {}
unsigned portrait_target() { return 0; }
}
void scene_retain_work(bool,bool,bool,live::DeferredScene *) {
    using namespace live;
    auto *slot=&same_color_bank;
''' + swap + r'''
}
''' + resume + r'''
int main() {
    using namespace live;
    bool earlier{},current{},other{};
    same_color_bank.gen=std::make_unique<Gen>(1,earlier);
    SC.gen=std::make_unique<Gen>(2,current);SC.valid=true;
    DeferredScene bank;
    bank.gen=std::make_unique<Gen>(3,other);
    bank.gen->dialogue_paint={11,2,3,4,0.75f,12,13};
    bank.gen->portrait_paint[0].link={1,11,2,1};
    bank.gen->portrait_paint[1].link={1,11,2,2};
    auto *pending_source=same_color_bank.gen.get();
    assert(scene_resume_retained(&bank));
    assert(!SC.gen->dialogue_paint);
    assert(!SC.gen->portrait_paint[0].link && !SC.gen->portrait_paint[1].link);
    assert(earlier && current && other);
    assert(SC.gen->id==3 && same_color_bank.gen->id==2);
    assert(LV.retired.size()==1 && LV.retired.front().get()==pending_source);
    LV.retired.clear(); // models scene_submitted after the copy was recorded
    assert(!earlier && current && other);

    // The pre-existing invalid-current path still keeps its pending owner.
    SC.valid=false;
    bank.gen=std::move(same_color_bank.gen);
    assert(scene_resume_retained(&bank));
    assert(SC.gen->id==2 && LV.retired.size()==1 && LV.retired.front()->id==3);
    LV.retired.clear();SC.gen.reset();
    assert(!other && !current);
}
'''
    source=tmp_path/'retained-bank-lifetime.cpp'
    binary=tmp_path/'retained-bank-lifetime'
    source.write_text(code)
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20',
                    '-I'+str(ROOT/'native'), '-I'+str(RT/'include'),
                    '-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all',str(source),'-o',str(binary)],check=True,timeout=45)
    subprocess.run([str(binary)],check=True,timeout=5)


def test_retained_bank_depth_authority(tmp_path):
    """Compile the real native bank eligibility/depth publication policy."""
    hw = (RT / 'src/gs/gpu/hwdraw.cpp').read_text()
    depth = hw[hw.index('template<class Owner>\nbool same_depth_layout('):
               hw.index('// Handles index the still-mutable scene recording')]
    target = hw[hw.index('static live::DeferredScene *scene_retained_target('):
                hw.index('static bool scene_resume_retained(')]
    color_fork = hw[hw.index('static bool scene_color_fork_compatible('):
                    hw.index('static void scene_bind_target(')]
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
    bool widescreen=true;
    float x_scale=.75f;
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
    float x_scale=.75f;
    unsigned fbp=0x1180,fbw=10,fpsm=1,zbp=0x2300,zpsm=0x3a;
    Gen *selection=nullptr;
} SC;
struct {
    struct { unsigned scale=1; } ctx;
    bool fringe_prepared=false;
    unsigned cursor=0;
} LV;
auto retained_scenes(){return std::array{&SD,&SD2};}
''' + depth + '\n} // namespace live\n' + target + color_fork + r'''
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
    SD.gen->logical_h=447;assert(!scene_retained_target(a,0x2300,0x3a,true));SD.gen->logical_h=448;
    SD.gen->x_scale=.8f;assert(!scene_retained_target(a,0x2300,0x3a,true));SD.gen->x_scale=.75f;
    LV.ctx.scale=2;assert(!scene_retained_target(a,0x2300,0x3a,true));LV.ctx.scale=1;
    SD.color_pages.set(100);assert(!scene_retained_target(a,0x2300,0x3a,true));SD.color_pages.reset(100);
    SC.color_pages.set(280);assert(!scene_retained_target(a,0x2300,0x3a,true));SC.color_pages.reset(280);
    SC.selection=SC.gen.get();assert(!scene_retained_target(a,0x2300,0x3a,true));SC.selection=nullptr;
    LV.cursor=1;assert(!scene_retained_target(a,0x2300,0x3a,true));LV.cursor=0;
    LV.fringe_prepared=true;assert(!scene_retained_target(a,0x2300,0x3a,true));LV.fringe_prepared=false;
    SC.widescreen=false;assert(!scene_retained_target(a,0x2300,0x3a,true));SC.widescreen=true;
    // An ordinary draw qualifies the retained bank against its requested
    // chart, even when its current bank is from a different render target.
    SC.widescreen=false;SC.width=256;
    assert(scene_retained_target(a,0x2300,0x3a,true,false)==&SD);
    SC.widescreen=true;SC.width=1280;
    SD.awaiting_source=false;assert(!scene_retained_target(a,0x2300,0x3a,true));
    SD.boundary=7;assert(scene_retained_target(a,0x2300,0x3a,true)==&SD);
    write.reset();write.set(1);invalidate_retained_depth(write);assert(SD.depth);
    write.set(280);invalidate_retained_depth(write);assert(!SD.depth&&SD.owned());

    // Same GS chart, two physical offscreen extents after a target change.
    // A fork copies the whole destination, so incompatible extents must
    // use the ordered memory import instead, even when the source is larger.
    const SceneColorTarget color{0x1180,4,0};
    Gen offscreen;
    offscreen.logical_w=256;offscreen.logical_h=256;
    offscreen.widescreen=false;offscreen.x_scale=1.f;
    const auto can_fork=[&](SceneColorTarget source) {
        return scene_color_fork_compatible(&offscreen,source,color,256,256,false,1.f,458,458);
    };
    offscreen.w=448;offscreen.h=458;assert(!can_fork(color));
    offscreen.w=458;offscreen.h=448;assert(!can_fork(color));
    offscreen.h=512;assert(!can_fork(color));
    offscreen.h=458;assert(can_fork(color));
    assert(can_fork({color.bp,color.bw,1}));  // CT24/CT32 share the color chart.
    assert(!can_fork({color.bp,color.bw,2}));
    assert(!can_fork({0,color.bw,0}));
    assert(!can_fork({color.bp,2,0}));
    offscreen.x_scale=.75f;assert(!can_fork(color));
}
'''
    source=tmp_path/'retained-bank.cpp'
    binary=tmp_path/'retained-bank'
    source.write_text(code)
    subprocess.run([*shlex.split(os.environ.get('CXX','g++')), '-std=c++20',
                    '-Wall','-Wextra','-Werror','-fsanitize=undefined',
                    '-fno-sanitize-recover=all',str(source),'-o',str(binary)],check=True,timeout=45)
    subprocess.run([str(binary)],check=True,timeout=5)
