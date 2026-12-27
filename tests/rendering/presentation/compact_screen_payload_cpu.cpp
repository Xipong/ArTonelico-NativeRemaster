#include "render/source/compact_payload.hpp"
#include "render/queue.hpp"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace ps2;
using namespace ps2::renderer;
using namespace ps2::renderer::source;
using G=scene_source::WorldMaterialGlobals;
using Primitive=screen_source::Primitive;

// A source primitive has both fields before AND after its material record.
// Compare full values, not just emitted positions or a storage-size assertion.
static Primitive source_primitive(unsigned i) {
    Primitive p;
    p.topology=scene_source::WorldTopology(i%7);
    p.context=i&1;p.smooth=i&2;p.textured=i&4;p.fog=i&8;p.blend=i&16;p.antialias=i&32;
    p.fixed_uv=i&64;p.count=1+i%4;p.material_only=i&128;
    p.projection=screen_source::Projection(i%3);
    for(unsigned j=0;j<p.vertices.size();++j) {
        auto &v=p.vertices[j];
        v.x=i*13+j;v.y=i*17+j;v.z=i*19+j;v.rgba=(i*23+j)*2654435761u;
        v.u=i*29+j;v.v=i*31+j;v.s=float(i-j)*.125f;v.t=float(i+j)*.5f;
        v.q=float(i+2*j)*.25f;v.fog=std::uint8_t(i+j*11);
    }
    p.texture.tex0=i*2654435761u;
    p.texture.image={std::uint64_t(i)+1,17};
    p.texture.palette.image={std::uint64_t(i)+2,19};
    p.texture.surface=i+3;
    p.sample_u={std::uint16_t(i*3),std::uint16_t(i*7)};
    p.sample_v={std::uint16_t(i*5),std::uint16_t(i*11)};
    p.frame=std::uint64_t(i)*0x100000001ull;
    if(i%3)p.material.second_context=bool(i%2);
    const auto value=std::uint64_t(i)*0x100000001ull;
    switch(i%8) {
    case 0:break;
    case 1:p.material.fields=G::scan_mask;p.material.scan_mask_value=value;break;
    case 2:p.material.fields=G::texture_alpha;p.material.texture_alpha_value=value;break;
    case 3:p.material.fields=G::fog_color;p.material.fog_color_value=value;break;
    case 4:p.material.fields=G::dither_matrix;p.material.dither_matrix_value=value;break;
    case 5:p.material.fields=G::dither;p.material.dither_value=value;break;
    case 6:p.material.fields=G::color_clamp;p.material.color_clamp_value=value;break;
    case 7:p.material.fields=G::alpha_blend;p.material.alpha_blend_value=value;break;
    }
    // The full fallback is mandatory even if an inactive word has a value.
    switch(i%13) {
    case 0:p.material.contexts[0].fields=scene_source::WorldMaterialContext::origin;
           p.material.contexts[0].origin_value=value;break;
    case 1:p.material.contexts[1].test_value=7;break;
    case 2:p.material.fields|=G::color_clamp|G::texture_alpha;break;
    case 3:p.material.scan_mask_value=value+1;break;
    default:break;
    }
    return p;
}

static void ordered_global_edits() {
    FieldGlobalEdits edits;
    const auto fog=[](std::uint64_t value) {
        G g;g.fields=G::fog_color;g.fog_color_value=value;
        return *SmallGlobals::pack(g);
    };
    const auto scope=[](bool value) {
        G g;g.second_context=value;return *SmallGlobals::pack(g);
    };
    assert(edits.append(1,fog(4)));
    assert(edits.append(1,scope(true)));
    assert(edits.append(2,fog(7)));
    // The final setter belongs to the prefix even without another draw.
    assert(edits.append(3,scope(false)));
    G expected;
    std::vector<std::pair<std::uint64_t,bool>> drawn;
    const auto consume=[&](const G &g){expected.overlay(g);};
    const auto record=[&]{drawn.emplace_back(expected.fog_color_value,expected.second_context.value_or(false));};
    edits.apply_before(0,consume);record();
    // Pausing exactly before an edited row preserves both writes; repeating
    // a receipt cannot reexecute a setter already consumed by that receipt.
    edits.apply_before(1,consume);record();edits.apply_before(1,consume);
    edits.apply_before(2,consume);record();edits.apply_before(3,consume);
    assert((drawn==std::vector<std::pair<std::uint64_t,bool>>{{0,false},{4,true},{7,true}}));
    assert(expected.fog_color_value==7 && expected.second_context==false);
    // The stripped visual writer sees the exact same material-only order,
    // independently of the raster cursor or the end of the run.
    std::size_t next=0;G stripped;unsigned seen=0;
    for(std::size_t n=0;n<=3;++n)edits.visit_before(n,next,[&](const G &g){stripped.overlay(g);++seen;});
    assert(seen==4 && stripped==expected);
    FieldGlobalEdits limit;
    for(std::size_t i=0;i<FieldGlobalEdits::limit;++i)assert(limit.append(i,fog(i)));
    assert(!limit.append(FieldGlobalEdits::limit,fog(0)));
    G invalid;invalid.fields=0x10000u;assert(!SmallGlobals::pack(invalid));
}

static void live_writer_edits() {
    struct Bank final:queue::Ring::Revision {
        std::unique_ptr<FieldGlobalEdits> edits=std::make_unique<FieldGlobalEdits>();
        std::uint64_t stripped_value{};
        unsigned stripped_count{};
        void release_visuals() override {
            G state;std::size_t next=0;
            for(std::size_t n=0;n<=2;++n)edits->visit_before(n,next,[&](const G &g) {
                state.overlay(g);++stripped_count;
            });
            stripped_value=state.fog_color_value;edits.reset();
        }
    };
    for(unsigned policy=0;policy<3;++policy) {
        queue::Ring ring;ring.start(8,true);ring.use_live_scene();
        const auto begin=[&](unsigned frame) {
            auto bank=std::make_shared<Bank>();ring.write_scene(1,0,bank);
            ring.prepare_operand<std::shared_ptr<Bank>>()=bank;
            const auto receipt=ring.defer_post({queue::kWorldScene,frame,0});
            assert(ring.can_extend(receipt));
            for(std::size_t n=1;n<=2;++n) {
                G state;state.fields=G::fog_color;state.fog_color_value=frame*100+n;
                assert(bank->edits->append(n,*SmallGlobals::pack_write(state)));
            }
            ring.seal(std::make_unique<queue::Ring::Picture>(frame,0));
            assert(!ring.can_extend(receipt)); // sealed rows can never accept a later setter
            return bank;
        };
        auto first=begin(1);
        if(policy==1)assert(ring.pin_latest()==1);
        if(policy==2)ring.post_boundary({queue::kState,77,0}); // exact observer closes writer ownership
        auto second=begin(2);
        assert(ring.pin_latest()==2);
        unsigned seen=0,pictures=0,observations=0;
        while(!ring.empty()) {
            queue::Header head;assert(ring.peek(head));
            if(head.type==queue::kPresent) {++pictures;ring.pop();continue;}
            if(head.type==queue::kState) {assert(head.arg0==77);++observations;ring.pop();continue;}
            assert(head.type==queue::kWorldScene);
            auto &bank=*ring.front_operand<std::shared_ptr<Bank>>();const auto frame=head.arg0;
            const auto phase=bank.acquire();
            if(frame==1 && policy==0) {
                assert(phase==queue::Ring::Revision::compact && !bank.edits && bank.stripped_value==102 && bank.stripped_count==2);
            } else {
                assert(phase==queue::Ring::Revision::reading && bank.edits);
                if(frame==2) {
                    const auto work=ring.consumed_work();
                    ring.select_before_writer(head,2,[&](const auto &picture,std::uint64_t after) {
                        return picture.header.arg0==2 && after==work+1;
                    });
                    assert(head.type==queue::kPresent);ring.pop();++pictures;
                    assert(ring.peek(head) && head.type==queue::kWorldScene && ring.consumed_work()==work);
                    assert(&bank==ring.front_operand<std::shared_ptr<Bank>>().get());
                }
                G state;unsigned writes=0;
                const auto consume=[&](const G &g){state.overlay(g);++writes;};
                bank.edits->apply_before(0,consume);
                bank.edits->apply_before(1,consume);assert(state.fog_color_value==frame*100+1);
                // The exact trailing setter survives the selected picture,
                // and is visible before a following observer or writer.
                bank.edits->apply_before(2,consume);assert(state.fog_color_value==frame*100+2 && writes==2);
            }
            ++seen;ring.pop();
        }
        assert(seen==2 && pictures==2 && observations==unsigned(policy==2));
        assert(!second->stripped_count);
        assert((first->stripped_count==2)==(policy==0));
    }
}

int main() {
    ordered_global_edits();
    live_writer_edits();
    constexpr unsigned count=4096;
    queue::Ring ring;ring.start(64,true);
    unsigned packed=0,full=0;
    // Let the producer run ahead across pages, including mixed packed and
    // full operands, then compare the exact journal in source-order.
    for(unsigned i=0;i<count;++i) {
        const auto p=source_primitive(i);
        if(const auto compact=CompactScreenPrimitive::pack(p)) {
            assert(compact->expand()==p);
            ++packed;ring.prepare_operand<CompactScreenPrimitive>()=*compact;
        } else {
            ++full;ring.prepare_operand<Primitive>()=p;
        }
        ring.post({queue::kScreenPrimitive,0,i});
        if(i%67==0)ring.seal(std::make_unique<queue::Ring::Picture>(i,0));
    }
    unsigned observed=0,seals=0;
    while(!ring.empty()) {
        queue::Header head;assert(ring.peek(head));
        if(head.type==queue::kPresent) {assert(head.arg0+1==observed);++seals;}
        else {
            assert(head.type==queue::kScreenPrimitive && head.arg1==observed);
            const auto p=source_primitive(observed++);
            if(const auto *compact=ring.front_operand_if<CompactScreenPrimitive>())assert(compact->expand()==p);
            else assert(ring.front_operand<Primitive>()==p);
        }
        ring.pop();
    }
    assert(observed==count && seals==(count-1)/67+1 && packed && full);
    std::printf("Compact ordered screen payload PASS: %u packed (%zu bytes), %u full (%zu bytes); globals %zu/%zu bytes\n",packed,sizeof(CompactScreenPrimitive),full,sizeof(Primitive),sizeof(SmallGlobals),sizeof(G));
}
