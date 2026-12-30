// Run the native owner through its guest callback boundaries, including a
// checkpoint taken while a draw is suspended and a second collection is live.
#include "../../fixtures/ram_probe.hpp"
#include "state_checkpoint.hpp"
#include "at1_scene_lists.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <semaphore>
#include <thread>
#include <vector>

namespace {
using namespace ps2;
constexpr unsigned stack=0x1e00000, second_stack=0x1d00000;
constexpr unsigned entry=0x1505e8, done=0x152ca8, draw_yield=0x1ff000;
constexpr unsigned objects=0x1a00000, unloaded=0x1a10000;
constexpr unsigned excluded=6, disabled=7;
constexpr unsigned object(unsigned ordinal) { return objects+608*ordinal; }
constexpr auto bits(float value) { return std::bit_cast<unsigned>(value); }

int thread=1;
bool slice=false, suspend_draw=false, edit_materials=false, recycle_model=false;
std::vector<unsigned> draws, material_phases, display_phases;
unsigned cameras{};

void require(bool ok,const char *why) { if(!ok) throw std::runtime_error(why); }

void prepare() {
    constexpr std::array<unsigned,10> types{2,3,2,1,4,4,2,3,5,0};
    constexpr std::array<float,10> depths{1,3,3,2,3,1,4,2,3,3};
    st32(0xa77af4,bits(4095.f));
    std::memcpy(g_ram+0xc26930,&at1_model_transform::identity,sizeof(at1_model_transform::identity));
    at1_model_collection::reset();
    hip_scene::ordered_models.clear();hip_scene::ordered_shapes.clear();
    for(unsigned i=0;i<types.size();++i) {
        at1_model_collection::publish(object(i),types[i],128+i,i==0 || i>=8);
        at1_model_collection::enable(object(i),i!=disabled);
        const at1_model_collection::BoundPoint point{bits(-500.f),0,0,bits(depths[i])};
        at1_model_collection::prepare_bounds(object(i),{point,point,point});
        st32(object(i)+44,99);
        st32(object(i)+88,99);
        st32(object(i)+108,99);
        st32(object(i)+124,99);
        st32(object(i)+288,i!=excluded);
        std::memcpy(g_ram+object(i)+320,&at1_model_transform::identity,sizeof(at1_model_transform::identity));
        std::memcpy(g_ram+object(i)+384,&at1_model_transform::identity,sizeof(at1_model_transform::identity));
        st32(object(i)+308,99);
        st32(object(i)+512,99);
        st32(object(i)+596,99);
        if(types[i]==1 || types[i]==2) {
            hip_scene::ordered_models.emplace(object(i),object(i));
            hip_scene::ordered_shapes[object(i)].object=object(i);
        }
    }
    draws.clear();
    material_phases.clear();
    display_phases.clear();
    cameras=0;
}

Cpu start(unsigned sp,unsigned count,int budget,unsigned base=objects) {
    Cpu cpu{};
    set32(cpu.r[4],base); set32(cpu.r[5],count);
    set32(cpu.r[29],sp); set32(cpu.r[31],done);
    cpu.r[16].d[0]=0x1234;
    cpu.budget=budget;
    return cpu;
}
}

#include "../../fixtures/ee_ram_only.hpp"
namespace ps2 {
std::uint64_t now() { return 0; }

bool preempt(Cpu &) {
    if(!slice) throw std::runtime_error("unexpected budget exit");
    return true;
}
namespace kernel { int current_thread() { return thread; } }
namespace at1_widescreen { Patch &session() noexcept { static Patch viewport;return viewport; } }

void bad_entry(Cpu &,unsigned) { throw std::runtime_error("unexpected continuation"); }
void dispatch(Cpu &cpu,unsigned,unsigned) {
    const auto model=cpu.r[4].w[0];
    const auto ordinal=(model-objects)/608;
    switch(cpu.pc) {
    case 0x14f7c4:
        if(ordinal>=8)require(at1_model_collection::registry.find(model)->ready,"unloaded unsorted model reached the author");
        require(at1_model_collection::micro_selection(model+44)==(ordinal==5 && edit_materials ? 219u : 128+ordinal),
                "model program not visible at the draw boundary");
        draws.push_back(ordinal);
        if(ordinal==2 && edit_materials) {
            at1_model_collection::publish(object(3),4,131,false);
            at1_model_collection::publish(object(5),1,219,false);
            if(suspend_draw) {
                suspend_draw=false;
                cpu.pc=draw_yield|kUnwind;
                return;
            }
        }
        if(ordinal==2 && recycle_model) {
            const auto bounds=at1_model_collection::bounds_at(object(5));
            at1_model_collection::retire(object(5));
            at1_model_collection::publish(object(5),4,133);
            at1_model_collection::prepare_bounds(object(5),bounds);
        }
        break;
    case 0x12c888:
        ++cameras;
        break;
    case 0x10ec9c:
        require(model==0xade9c0,"display callback address changed");
        display_phases.push_back(cpu.r[5].w[0]);
        break;
    case 0x10e8f8:
    case 0x10e6b8:
        require(model==0xade9c0 && cpu.r[5].d[0]==0,"display callback arguments changed");
        material_phases.push_back(cpu.r[6].w[0]);
        break;
    default: throw std::runtime_error("unexpected callback from the model collection");
    }
    cpu.pc=cpu.r[31].w[0];
}
}

namespace {
void check_result(const Cpu &cpu,unsigned sp,bool changed) {
    const std::vector<unsigned> expected=changed ? std::vector<unsigned>{8,9,2,1,0,5,4,3} :
        std::vector<unsigned>{8,9,2,1,0,3,4,5};
    require(cpu.pc==done && cpu.r[29].w[0]==sp && cpu.r[16].d[0]==0x1234,"caller continuation or registers changed");
    for(unsigned ordinal:{0u,2u,3u}) {
        const auto &shape=hip_scene::ordered_shapes.at(object(ordinal));
        require(shape.bounds && !shape.buckets,"list admission projected an undemanded depth range");
    }
    require(!hip_scene::ordered_shapes.at(object(excluded)).bounds,"rejected model reached triangle admission");
    require(draws==expected,"depth, tie, or live material/ordinal order changed");
    require(material_phases==std::vector<unsigned>{1,3,1},"phase effects changed");
    require(cameras==2 && display_phases==std::vector<unsigned>{0,2},"background pass ordering changed");
    for(unsigned ordinal=0;ordinal<10;++ordinal)
        for(unsigned offset:{44u,88u,108u,124u,308u,512u,596u})
            require(ld32(object(ordinal)+offset)==99,"model collection wrote a retired guest field");
}

void material_publication() {
    at1_geometry::WorldResources resources;
    std::array<std::uint8_t,16> bytes{37};
    std::atomic_uint decodes{};
    std::binary_semaphore entered(0),resume(0);
    const auto publisher=std::this_thread::get_id();
    bool blocked=false;
    const auto read=[&]{return std::span(bytes);};
    auto base=resources.get_material(0x4100,bytes.size(),read,[&](scene_source::WorldMaterial &out,auto input) {
        ++decodes;
        if(std::this_thread::get_id()!=publisher) {
            entered.release();
            blocked=!resume.try_acquire_for(std::chrono::seconds(5));
        }
        out.values.fields=scene_source::WorldMaterialValues::fog_color;
        out.values.fog_color_value=input.front();
    });
    auto overlay=resources.get_material(0x4120,bytes.size(),read,[](scene_source::WorldMaterial &out,auto input) {
        out.values.fields=scene_source::WorldMaterialValues::dither;
        out.values.dither_value=input.front();
    },base);
    require(!decodes && base && overlay && base!=overlay,"EE publication decoded a material dependency");
    bytes.fill(81);
    resources.clear();
    std::uint64_t graphics_value{};
    std::thread graphics([&]{graphics_value=overlay->values.fog_color_value;});
    entered.acquire();
    const auto exact=*overlay;
    resume.release();
    graphics.join();
    require(graphics_value==37 && exact.values.fog_color_value==37 && exact.values.dither_value==37 &&
            decodes==2 && !blocked,"an exact observation joined graphics or read recycled material bytes");
}

void callback_order() {
    using namespace at1_model_collection;
    Pass pass;
    for(unsigned count:{0u,1u,16u,17u,4097u,8192u,23u}) {
        pass.entries.clear();
        for(unsigned i=0;i<count;++i)
            pass.entries.push_back({i*2,(i*23u+i/32u)%4096u,9000u+i});
        auto expected=pass.entries;
        std::sort(expected.begin(),expected.end());
        pass.order_for_callbacks();
        for(unsigned i=0;i<count;++i) {
            const auto &actual=pass.entries[i],&wanted=expected[i];
            require(actual.depth==wanted.depth && actual.ordinal==wanted.ordinal &&
                    actual.lifetime==wanted.lifetime,"source callback order lost a key, ordinal or lifetime");
        }
    }
}

void retained_uv_input_words() {
    using namespace hip_scene;
    auto input=std::make_shared<UvWords>();
    std::vector<UvWord> expected;
    std::vector<std::weak_ptr<const scene_source::WorldGeometry>> leases;
    unsigned seed=0x9a71u;
    const auto bits=[&] {
        seed=1664525u*seed+1013904223u;
        return std::bit_cast<float>(seed);
    };
    // Two groups in one bank, including an incomplete raster tail. Values
    // are exact bits, not floating-point comparisons or re-evaluation.
    for(unsigned group=0;group<2;++group) {
        auto geometry=std::make_shared<scene_source::WorldGeometry>();
        geometry->count=3+group;geometry->vertices.resize(geometry->count);
        const UvWord count{geometry->count|(group?0x8000u:0),3};
        const UvWord attributes{group?16u:8u,0};
        expected.push_back(count);expected.push_back(attributes);
        for(auto &vertex:geometry->vertices) {
            for(auto *values:{&vertex.local,&vertex.normal,&vertex.extra})
                for(auto &value:*values)value=bits();
            for(auto &value:vertex.uv)value=bits();
            expected.push_back(uv_word(vertex.local.data()));
            expected.push_back(uv_word(vertex.normal.data()));
            expected.push_back(uv_word(vertex.uv.data()));
            expected.push_back(uv_word(vertex.extra.data()));
        }
        leases.emplace_back(geometry);
        input->append(count,attributes,std::move(geometry));
    }
    require(input->size()==expected.size(),"authored UV input extent changed");
    for(unsigned i=0;i<expected.size();++i)
        require(input->at(i)==expected[i],"authored UV input differs from packed words");
    UvBoundary bank;
    bank.reset(true);
    constexpr unsigned start=uv_slots-3;
    bank.authored_words(start,input->size(),input,0);
    input.reset();
    for(const auto &lease:leases)require(!lease.expired(),"UV history lost its original geometry");
    const UvWord replacement{0x80000000u,0x7fc00000u};
    bank.literal(4,replacement);
    state::Writer first;bank.state(first);
    std::array<UvWord,uv_slots> oracle{};
    for(unsigned i=0;i<expected.size();++i)oracle[(start+i)&uv_slot_mask]=expected[i];
    oracle[4]=replacement;
    state::Writer packed;packed.pod(oracle);
    require(first.out==packed.out,"lazy authored input changed serialized Bank8 bytes");
    bank.reset(true);
    for(const auto &lease:leases)require(lease.expired(),"obsolete authored input retained geometry");
    state::Reader restored(first.out.data(),first.out.size());
    bank.state(restored);
    state::Writer saved;bank.state(saved);
    require(saved.out==packed.out,"lazy authored input changed checkpoint restoration");
}

void shared_vertex_windows() {
    using namespace scene_source;
    using View=WorldGeometry::VertexView;
    auto table=std::make_shared<View::Table>(10);
    for(unsigned i=0;i<table->size();++i) {
        auto &v=(*table)[i];
        v.local={float(i),0,1,.125f};
        v.normal={0,0,1,float(i)/64.f};
        v.uv={float(i*2),float(i*3)};
        v.q=float(i)/32.f;v.uv_w=.25f;
        v.extra={float(i),128,0,128};
    }
    const auto position=std::make_shared<const View::Order>(View::Order{9,8,7,6,5,4,3,2,1,0});
    const auto appearance=std::make_shared<const View::Order>(View::Order{0,1,2,3,4,5,6,7,8,9});
    const auto view=std::make_shared<const View>(table,true,3,5,true,position,appearance);
    WorldGeometry group(view);
    group.revision=1;group.count=5;group.topology=WorldTopology::points;
    require(group.vertices.empty() && group.vertex_extent()==5 && valid(group),"immutable source view did not validate");
    for(unsigned i=0;i<group.count;++i) {
        const auto slot=i ? i+2 : 0;
        auto expected=(*table)[(*position)[slot]];
        const auto &a=(*table)[slot];
        expected.uv=a.uv;expected.q=a.q;expected.uv_w=a.uv_w;expected.extra=a.extra;
        require(group.vertex(i)==expected,"vertex window changed carried or authored appearance");
        require(view->weight(i)==WorldNormalPrefixPlan::Weight{expected.local[3],expected.normal[3],expected.q,expected.uv_w},
                "vertex window weights use the wrong source stream");
    }
    // A changed position with identical weights must not invalidate the
    // normal dependencies of all following groups.
    auto edited=std::make_shared<View::Table>(*table);
    (*edited)[9].local[0]+=2;
    auto edit=std::make_shared<const View>(edited,true,3,5,true,position,appearance);
    WorldNormalPrefixPlan prior,next;
    prior.append_view(view);next.append_view(edit);
    require(prior.same_group(next,0),"position-only dirty edit lost normal prefix reuse");
    WorldGeometry changed(edit);changed.count=group.count;
    require(!group.same_vertices(changed),"changed source geometry retained an obsolete revision");
    // Neither the old view nor its normal plan borrows mutable source data.
    prior.seal();next.seal();
    const auto a=prior.resolve(0),b=next.resolve(0);
    require(a.size()==b.size() && !std::memcmp(a.data(),b.data(),a.size_bytes()),
            "unchanged weights produced different normal rows");
    require(group.vertex(0).local[0]==9.f && changed.vertex(0).local[0]==11.f,
            "new source snapshot modified a retained fan center");
    auto weighted=std::make_shared<View::Table>(*edited);
    (*weighted)[0].q=.75f;
    WorldNormalPrefixPlan weights;
    weights.append_view(std::make_shared<const View>(weighted,true,3,5,true,position,appearance));
    require(!prior.same_group(weights,0),"changed appearance weight reused an obsolete prefix");
}

void append_weights(scene_source::WorldNormalPrefixPlan &plan,unsigned count,auto generate) {
    using View=scene_source::WorldVertexView;
    auto vertices=std::make_shared<View::Table>(count);
    for(unsigned i=0;i<count;++i) {
        const auto w=generate(i);
        auto &v=(*vertices)[i];
        v.local[3]=w[0];v.normal[3]=w[1];v.q=w[2];v.uv_w=w[3];
    }
    plan.append_view(std::make_shared<const View>(vertices,true,0,count));
}

void uniform_ordered_weights() {
    using namespace scene_source;
    hip_scene::OrderedSection section;
    section.vertices.resize(12);
    for(unsigned i=0;i<12;++i) {
        auto &v=section.vertices[i];
        v.local={float(i),0,1,.125f};v.normal={0,0,1,.25f};
        v.q=.0625f;v.uv_w=-0.f;v.uv={float(i),float(i+1)};
        section.authored_order.push_back(i);
        if(i%3==2)section.triangles.push_back({i-2,i-1,i});
    }
    const auto project=[&](float direction) {
        const hip_scene::DepthRow row{bits(direction),0,0,0};
        section.project(std::make_shared<const hip_scene::OrderBuckets>(
            hip_scene::OrderBounds{row,{{bits(-20.f)},{bits(20.f)},{}}}));
    };
    section.freeze_vertices(true);project(1.f);
    auto first=section.vertex_window(0,9,false);
    const std::weak_ptr<const WorldGeometry::VertexView> first_view=first;
    const std::weak_ptr<const DeferredIndexOrder> first_order=section.frozen_order;
    WorldNormalPrefixPlan before,after,oracle;
    before.append_view(first);before.seal();
    project(-1.f);
    auto second=section.vertex_window(0,9,false);
    after.append_view(second);after.seal();
    require(!first->identical(*second) && before.same_group(after,0),
        "uniform weights must share prefixes without equating different geometry orders");
    require(!section.frozen_order->ready() && !first_order.lock()->ready(),
        "uniform weight admission must not evaluate either depth order");
    first.reset();
    require(first_view.expired() && first_order.expired(),
        "a constant normal group retained obsolete geometry or its deferred order");
    const WorldNormalPrefixPlan::Weight expected{.125f,.25f,.0625f,-0.f};
    append_weights(oracle,9,[&](unsigned){return expected;});oracle.seal();
    const auto original=oracle.resolve(0),reused=before.resolve(0),current=after.resolve(0);
    require(original.size_bytes()==reused.size_bytes() && original.size_bytes()==current.size_bytes() &&
        !std::memcmp(original.data(),reused.data(),original.size_bytes()) &&
        !std::memcmp(original.data(),current.data(),original.size_bytes()),
        "retained uniform normal rows changed exact residual or blend words");
    require(!section.frozen_order->ready(),"normal resolution forced unrelated triangle sorting");
    for(const bool all:{false,true}) {
        hip_scene::OrderedSection sign;
        sign.vertices=*section.frozen->vertices;sign.authored_order=*section.frozen->authored;
        sign.triangles=section.frozen->triangles;
        if(all)for(auto &vertex:sign.vertices)vertex.uv_w=0.f;
        else sign.vertices[4].uv_w=0.f;
        sign.freeze_vertices(true);
        WorldNormalPrefixPlan edited;
        edited.append_view(sign.vertex_window(0,9,false));
        require(!before.same_group(edited,0),"signed-zero weight edit reused a bit-distinct prefix");
    }
    // A changed Q invalidates uniformity but stays in its authored slot
    // unless the material also sorts appearance with position.
    hip_scene::OrderedSection mixed;
    mixed.vertices=*section.frozen->vertices;mixed.authored_order=*section.frozen->authored;
    mixed.triangles=section.frozen->triangles;mixed.vertices[4].q=.75f;
    mixed.freeze_vertices(true);
    const auto camera=std::make_shared<const hip_scene::OrderBuckets>(
        hip_scene::OrderBounds{{bits(1.f)},{{bits(-20.f)},{bits(20.f)},{}}});
    mixed.project(camera);
    auto mixed_view=mixed.vertex_window(0,9,false);
    WorldNormalPrefixPlan changed,changed_oracle;
    changed.append_view(mixed.weight_window(mixed_view,0,9,false));changed.seal();
    const auto a=changed.resolve(0);
    require(mixed.stable_weights() && !mixed.frozen_order->ready(),
        "authored slot weights evaluated a camera order");
    append_weights(changed_oracle,9,[&](unsigned i) {
        const auto vertex=mixed_view->vertex(i);
        return WorldNormalPrefixPlan::Weight{vertex.local[3],vertex.normal[3],vertex.q,vertex.uv_w};
    });changed_oracle.seal();
    require(!before.same_group(changed,0),"a nonuniform weight edit reused the prior normal prefix");
    const auto b=changed_oracle.resolve(0);
    require(a.size_bytes()==b.size_bytes() && !std::memcmp(a.data(),b.data(),a.size_bytes()),
        "nonuniform weights changed their authored recurrence");
    mixed.ordered_appearance=true;
    require(!mixed.stable_weights(),"sorted Q must follow its triangle");
    mixed.ordered_appearance=false;
    mixed.vertices=*section.frozen->vertices;mixed.authored_order=*section.frozen->authored;
    mixed.triangles=section.frozen->triangles;mixed.vertices[4].normal[3]=-.25f;
    mixed.freeze_vertices(true);mixed.project(camera);
    require(!mixed.stable_weights(),"varying normal weights must follow their triangle");
}

void independent_uv_receipts() {
    using namespace scene_source;
    auto expression=std::make_shared<WorldUvExpression>();
    expression->literal={0xffffffffu,0x80000000u};
    auto value=std::make_shared<WorldUvValue>(expression);
    std::weak_ptr<const WorldUvExpression> lease=expression;
    expression.reset();
    std::binary_semaphore pinned(0),resume(0);
    std::shared_ptr<const WorldUvExpression> old;
    std::thread reader([&]{
        old=value->source_snapshot([&]{pinned.release();resume.acquire();});
    });
    pinned.acquire();
    const auto endpoint=world_uv_words(value);
    value->retire_source();
    const bool independent=endpoint==IndependentUv<WorldUvExpression>::Words{0xffffffffu,0x80000000u} &&
        !value->source_snapshot() && !lease.expired();
    resume.release();reader.join();
    require(independent && old && old->literal==*endpoint,
            "UV retirement waited for a source reader or lost its exact words");
    old.reset();
    require(lease.expired() && world_uv_words(value)==endpoint,
            "UV receipt retained an obsolete source or changed endpoint");

    // Thousands of outstanding authored values can accumulate while the
    // renderer is stopped. The EE checkpoint must not consume recursive stack.
    std::vector<std::shared_ptr<WorldUvValue>> chain;
    chain.reserve(8192);
    for(unsigned i=0;i<8192;++i) {
        auto expr=std::make_shared<WorldUvExpression>();
        expr->literal={i,~i};
        if(!chain.empty()) {
            auto program=std::make_shared<WorldModelState>();
            program->uv=chain.back();expr->program=std::move(program);
        }
        chain.push_back(std::make_shared<WorldUvValue>(expr,i));
    }
    require(world_uv_words(chain.back())==IndependentUv<WorldUvExpression>::Words{8191,~8191u},
            "long UV chain lost its terminal exact value");
    for(unsigned i=0;i<chain.size();++i) {
        require(chain[i]->endpoint()==IndependentUv<WorldUvExpression>::Words{i,~i},
                "long UV chain failed to publish a predecessor");
        chain[i]->retire_source();
    }
}

void selected_uv_layout() {
    using namespace hip_scene;
    Part part;
    part.capacity=30;
    auto &mesh=part.meshes.emplace_back();
    auto geometry=std::make_shared<scene_source::WorldGeometry>();
    geometry->count=3;geometry->vertices.resize(3);
    mesh.input_words=14;
    mesh.count_word=3;
    mesh.kind=5;
    mesh.source_geometry=mesh.geometry=geometry;
    part.sections.push_back({0,0,2,0,1});
    const auto builds=[&] {
        unsigned count=0;
        for(const auto &mode:part.layout->plans)for(const auto &bank:mode)count+=bank.has_value();
        return count;
    };
    unsigned selected=0;
    for(auto mode:{UvMode::animated,UvMode::plain,UvMode::anchor,UvMode::marker})for(bool bank:{true,false}) {
        const auto &plan=part.uv_plan(mode,bank);
        require(builds()==++selected && &part.uv_plan(mode,bank)==&plan,
                "UV layout compiled an unused bank/program or discarded a previous plan");
        std::array<UvSource,uv_slots> sources{};
        for(const auto &transfer:plan.transfers)
            std::fill_n(sources.begin()+transfer.destination,transfer.count,transfer.producer.kind);
        const auto input=uv_input_base(bank);
        require(sources[24]==UvSource::section_coefficient && sources[input]==UvSource::authored_input &&
                sources[input+30]==UvSource::output_header && sources[input+34]==UvSource::vertex &&
                sources[uv_input_base(!bank)]==UvSource::incoming && plan.reverse_side &&
                plan.has_sample(0)==(mode==UvMode::animated) && plan.capture_count==1,
                "selected source bank lost its own transfers, capture or phase");
        require(sources[118]==(mode==UvMode::anchor || mode==UvMode::marker ? UvSource::marker : UvSource::incoming) &&
                sources[119]==(mode==UvMode::anchor ? UvSource::anchor : UvSource::incoming),
                "UV marker or anchor crossed program ownership");
    }
    require(!mesh.input,"UV planning constructed an unread input bank");
    const auto words=part.authored_input(0);
    require(words->size()==14 && words->at(0)==UvWord{3,5} && part.authored_input(0)==words,
            "first actual UV read lost the bank header or its lease");
}

const auto &order_indices(const hip_scene::OrderedSection &section) {
    return section.frozen_order ? section.frozen_order->indices() : *section.frozen->authored;
}

void lazy_shape_order() {
    using namespace hip_scene;
    OrderedShape shape;
    shape.parts.resize(2);
    for(auto &part:shape.parts) {
        auto &section=part.sections.emplace_back();
        // Three faces (two tied) and an incomplete list tail. Positions
        // change depth when the view is reversed; appearance remains tied
        // to the original authored slot, including the incomplete tail.
        for(unsigned i=0;i<10;++i) {
            scene_source::WorldVertex v{};
            v.local={i<3 ? 1.f : i<6 ? 3.f : i<9 ? 1.f : 2.f,0,0,1};
            v.uv={float(i),float(i+10)};
            section.vertices.push_back(v);
            section.authored_order.push_back(i);
        }
        section.triangles={{0,1,2},{3,4,5},{6,7,8}};
        section.freeze_vertices(true);
    }
    const at1_model_collection::Bounds bounds{{bits(1.f),0,0,bits(1.f)},
        {bits(3.f),0,0,bits(1.f)},{bits(2.f),0,0,bits(1.f)}};
    const OrderBounds forward{{bits(1.f),0,0,0},bounds};
    const OrderBounds reverse{{bits(-1.f),0,0,0},bounds};
    OrderedPart single;
    auto &face=single.sections.emplace_back();
    face.vertices.resize(4);
    face.authored_order={0,1,2,3};
    face.triangles={{0,1,2}};
    face.freeze_vertices(true);
    single.resolve(std::make_shared<const OrderBuckets>(forward));
    single.resolve(std::make_shared<const OrderBuckets>(reverse));
    require(single.revision==1 && !face.depth && order_indices(face)==*face.frozen->authored,
            "camera change rebuilt a single fixed triangle and its tail");
    shape.update(forward);
    require(!shape.parts[0].applied_projection && !shape.parts[1].applied_projection &&
            !shape.parts[0].sections[0].depth,"projection sorted an unused part");
    auto &first=shape.resolve_part(0);
    const std::vector<VertexIndex> forward_order{3,4,5,6,7,8,0,1,2,9};
    const std::vector<VertexIndex> reverse_order{6,7,8,0,1,2,3,4,5,9};
    auto &section=first.sections[0];
    const auto held=section.vertex_window(0,10,false);
    require(first.applied_projection && !first.applied_projection->parameters.ready(),
            "selecting a part calculated its raster depth range");
    require(section.frozen_order && !section.frozen_order->ready() && !held->ready() &&
            !section.depth->depths.ready() && !section.frozen->layout.ready(),
            "EE part publication resolved triangle order or depth layout");
    hip_scene::UvBoundary bank;bank.reset(true);
    auto geometry=std::make_shared<scene_source::WorldGeometry>(held);
    geometry->count=10;geometry->revision=1;geometry->topology=scene_source::WorldTopology::points;
    auto input=std::make_shared<UvWords>();
    input->append({10,3},{0,0},geometry);
    bank.authored_words(0,input->size(),input,0);
    const auto uv=bank.sample(2,0);
    require(!held->ready() && !uv->endpoint(),"Bank8 sampling forced a triangle sort on EE");
    require(order_indices(section)==forward_order && first.revision==2 &&
            !shape.parts[1].applied_projection,"first consumer did not resolve only its own order");
    require(scene_source::world_uv_words(uv)==uv_word(held->vertex(0).local.data()),
            "deferred Bank8 read changed the selected source words");
    const auto revision=first.revision;
    shape.update(reverse);
    shape.update(forward);
    require(shape.resolve_part(0).revision==revision,"unobserved projection invalidated retained geometry");
    shape.update(reverse);
    require(order_indices(first.sections[0])==forward_order,"source update eagerly changed the prepared order");
    auto &changed=shape.resolve_part(0).sections[0];
    require(!changed.frozen_order->ready() && held->vertex(0).local[0]==3.f,
            "a later publication mutated a held order or resolved a new one on EE");
    require(order_indices(changed)==reverse_order &&
            first.revision==revision+1,"selected part did not resolve the latest projection");
    require(!shape.parts[1].applied_projection && !shape.parts[1].sections[0].depth,
            "unselected part allocated sort scratch");
    const auto &second=shape.resolve_part(1);
    require(order_indices(second.sections[0])==reverse_order && second.revision==2,
            "newly selected part failed to use the current projection");
    for(unsigned i=0;i<10;++i) {
        const auto v=second.sections[0].vertex_window(0,10,false)->vertex(i);
        require(v.local==(*second.sections[0].frozen->vertices)[reverse_order[i]].local &&
                v.uv==(*second.sections[0].frozen->vertices)[i].uv,"depth order changed authored appearance slots");
    }

    // Expand the box in Y only. Once another part has read the new bounds,
    // the same effective X range can reuse the already-published geometry.
    const auto reverse_revision=first.revision;
    const auto reverse_view=changed.vertex_window(0,10,false);
    auto expanded=bounds;
    expanded.upper[1]=bits(10.f);
    shape.update(expanded,reverse.row);
    require(order_indices(shape.resolve_part(1).sections[0])==reverse_order,
            "unprojected Y bounds changed the reverse depth order");
    require(shape.resolve_part(0).revision==reverse_revision &&
            reverse_view->identical(*changed.vertex_window(0,10,false)),
            "already-resolved equivalent bounds replaced a geometry view");

    // Different constant W projections put every face in bucket zero.
    // Their equivalence does not require either depth range to be computed.
    shape.update(bounds,{0,0,0,bits(4.f)});
    const auto flat_revision=shape.resolve_part(0).revision;
    const auto flat=changed.vertex_window(0,10,false);
    shape.update(bounds,{0,0,0,bits(8.f)});
    require(shape.resolve_part(0).revision==flat_revision &&
            flat->identical(*changed.vertex_window(0,10,false)) && !flat->ready() &&
            !shape.buckets->parameters.ready(),"new constant W replaced or evaluated a deferred order");
    require(order_indices(changed)==std::vector<VertexIndex>{6,7,8,3,4,5,0,1,2,9},
            "flat order lost reverse insertion or the authored tail");
    shape.update(reverse);
    require(shape.resolve_part(0).revision==flat_revision+1 && order_indices(changed)==reverse_order &&
            flat->vertex(0).local[0]==1.f,"nonflat depth reused or rewrote the retained flat order");
}

void roundtrip() {
    const geometry_fixture::Checkpoint writer(at1_model_collection::source_state);
    require(writer.rejects_truncation() && at1_model_collection::registry.find(object(0)),
            "truncated checkpoint replaced the current model registry");
    at1_model_collection::reset();
    writer.restore();
}
}

void check_ordered_positions() {
    using namespace ps2;
    hip_scene::OrderedSection section;
    section.vertices.resize(10);
    for(unsigned i=0;i<10;++i) {
        const float x=i<6 ? 3.f : 1.f; // two overlapping source triangles
        section.vertices[i].local={x,float(i%3),0.f,i==8 ? -0.f : 0.f};
        section.vertices[i].uv[0]=float(i); // same Z must not merge appearance
    }
    section.triangles={{0,1,2},{3,4,5},{6,7,8}};
    section.authored_order={0,1,2,3,4,5,6,7,8,9}; // authentic un-sorted tail
    section.freeze_vertices(true);
    hip_scene::OrderBounds projection{{bits(-1.f)},{{},{bits(4095.f)},{}}};
    const auto select=[&] {
        return section.project(std::make_shared<const hip_scene::OrderBuckets>(projection));
    };
    require(select() &&
        order_indices(section)==std::vector<std::uint32_t>({6,7,8,3,4,5,0,1,2,9}),
        "shared depth lost triangle order, prepend tie, or untouched tail");
    const auto first=section.vertex_window(0,10,false)->vertex(0);
    require(first.local[0]==1.f && first.uv[0]==0.f,
        "shared depth lost independent appearance slots");
    section.ordered_appearance=true;
    require(section.vertex_window(0,10,false)->vertex(0).uv[0]==6.f,"ordered appearance lost its authored vertex");
    projection.row[0]=bits(1.f);
    select();
    require(order_indices(section)==std::vector<std::uint32_t>({3,4,5,0,1,2,6,7,8,9}),
        "new camera did not reproject exact source depths");
    projection.bounds={};
    require(select() &&
        order_indices(section)==std::vector<std::uint32_t>({6,7,8,3,4,5,0,1,2,9}),
        "new scale reused old buckets for a matching camera row");
}

void check_depth_bucket_quantization() {
    using namespace ps2;
    std::uint32_t random=0xfbc0321u;
    const auto word=[&] {random^=random<<13;random^=random>>17;random^=random<<5;return random;};
    const std::array<std::uint32_t,8> scales{0u,0x80000000u,1u,0x807fffffu,
        bits(-3.f),bits(3.f),0x7fffffffu,0xffffffffu};
    for(unsigned scenario=0;scenario<30;++scenario) {
        auto source=std::make_shared<hip_scene::OrderedSource>();
        auto vertices=std::make_shared<hip_scene::OrderedSource::VertexView::Table>(72);
        for(unsigned i=0;i<vertices->size();++i) {
            for(auto &value:(*vertices)[i].local)value=std::bit_cast<float>(word());
            // Exercise both compacted positions and disjoint source lists.
            if(scenario%3==0 && i>=8)(*vertices)[i].local=(*vertices)[i%8].local;
            (*vertices)[i].uv[0]=float(i);
        }
        auto authored=std::make_shared<hip_scene::OrderedSource::VertexView::Order>();
        const auto count=scenario%3==1 ? 24u : 160u;
        for(unsigned i=0;i<count;++i) {
            hip_scene::Triangle triangle;
            for(unsigned j=0;j<3;++j)triangle[j]=scenario%3==1 ? i*3+j : word()%vertices->size();
            source->triangles.push_back(triangle);
            authored->insert(authored->end(),triangle.begin(),triangle.end());
        }
        authored->insert(authored->end(),{0u,1u}); // incomplete authored tail
        source->vertices=vertices;source->authored=authored;
        const hip_scene::DepthRow row{word(),word(),word(),word()};
        auto from=row;
        from[3]^=0x80000000u;
        hip_scene::OrderedDepthRow initial(source,row),pan(source,from,&initial);
        pan.project();
        hip_scene::OrderedDepthRow projection(source,row,&pan);
        require(projection.project()==initial.project(),"camera pan altered exact vertex depths");
        const std::array<std::uint32_t,9> uppers{word(),0u,0x80000000u,1u,0x807fffffu,
            0x7f7fffffu,0xff7fffffu,0x7fffffffu,0xffffffffu};
        for(const auto scale:scales)for(const auto upper:uppers) {
            std::vector<std::pair<unsigned,unsigned>> sorted;
            for(unsigned i=0;i<source->triangles.size();++i) {
                std::array<std::uint32_t,3> values;
                for(unsigned j=0;j<3;++j) {
                    const auto v=std::bit_cast<hip_scene::DepthRow>((*vertices)[source->triangles[i][j]].local);
                    values[j]=fp::mul(row[0],v[0]);
                    for(unsigned k=1;k<4;++k)values[j]=fp::add(values[j],fp::mul(row[k],v[k]));
                }
                const auto minimum=*std::min_element(values.begin(),values.end(),
                    [](auto a,auto b){return fp::key(a)<fp::key(b);});
                std::uint32_t status=0;
                const auto bucket=std::clamp(std::bit_cast<std::int32_t>(fp::cvt_w_s(
                    fp::ee::mul(status,fp::ee::sub(status,minimum,upper),scale))),0,4095);
                sorted.emplace_back(unsigned(bucket),count-1-i);
            }
            std::sort(sorted.begin(),sorted.end());
            auto expected=*authored;
            auto target=expected.begin();
            for(const auto &[bucket,reverse]:sorted)
                target=std::ranges::copy(source->triangles[count-1-reverse],target).out;
            require(projection.order(upper,scale)==expected,
                "HiP quantization changed signed-depth buckets, prepend ties, or authored tails");
        }
    }
}

static void shape_record_resumes() {
    using namespace at1_scene_lists::hip_shape;
    constexpr unsigned base=0x1870000;
    for(bool mesh:{false,true}) {
        // The section flag must not contribute to its mesh offset.
        st32(base+28,1);
        st32(base+32,0x8001);
        const auto first=base+(mesh ? 80 : 16);
        st32(first+4,3);
        st32(first+28+4,7);
        st32(first+28+44+4,0);
        auto cpu=start(stack,3,0,base);
        slice=true;
        locate(cpu,mesh ? Entry::mesh : Entry::block);
        require(cpu.pc==((mesh ? 0x33b8b0u : 0x33b7d8u)|kUnwind) &&
                cpu.r[mesh ? 6 : 4].w[0]==first+28 && cpu.r[5].w[0]==2 &&
                cpu.budget==(mesh ? -17 : -9),"HiP record cursor or first yield changed");
        slice=false;
        cpu.budget=16;
        locate(cpu,mesh ? Entry::next_mesh : Entry::next_block);
        require(cpu.pc==done && cpu.r[2].w[0]==first+88 && !cpu.r[5].d[0] && cpu.budget==0,
                "HiP record resume skipped a descriptor or changed its clock");
    }
}

static void live_range_selection() {
    using namespace at1_model_collection;
    Registry live;
    const ModelRange first{objects,6},nested{object(2),2};
    live.publish(object(0)+16,DrawClass::foreground,99);
    live.publish(object(4),DrawClass::foreground,100);
    require(live.next(first,0,CollectionPhase::foreground)==4 && !live.find(objects),
            "off-stride model leaked into the range");
    live.publish(object(2),DrawClass::foreground,101);
    require(live.next(first,0,CollectionPhase::foreground)==2,"new model missed by a live range");
    live.publish(object(2),DrawClass::overlay,102);
    require(live.next(first,0,CollectionPhase::foreground)==4 &&
            live.next(nested,0,CollectionPhase::ordered)==0,"reclassification or nested range lost");
    live.retire(object(2));
    require(!live.find(object(2)) && live.next(first,0,CollectionPhase::ordered)==first.count,
            "retired model remained visible on range resume");
}

int main() try {
    shape_record_resumes();
    live_range_selection();
    constexpr unsigned transform=0x1800000, unrelated=transform+64;
    const auto initial=at1_model_transform::identity;
    std::memcpy(g_ram+transform,&initial,sizeof initial);
    bool unrelated_ready=false;
    publish_ram_probe(unrelated,4,[&](std::uint8_t *out) {
        unrelated_ready=true;
        const auto value=bits(9.f);
        std::memcpy(out,&value,sizeof value);
    });
    require(at1_model_transform::read_aligned<at1_model_transform::Matrix>(transform+7)==initial &&
            !unrelated_ready,"reading an aligned model transform observed unrelated pixels");
    publish_ram_probe(transform+16,16,[](std::uint8_t *out) {std::memset(out,0,16);});
    auto changed=initial;
    changed[1]={};
    require(at1_model_transform::read_aligned<at1_model_transform::Matrix>(transform)==changed &&
            !unrelated_ready,"reading an aligned model transform must consume just its own bytes");
    require(ld32(unrelated)==bits(9.f) && unrelated_ready,"unrelated device bytes were lost");
    material_publication();
    callback_order();
    retained_uv_input_words();
    shared_vertex_windows();
    uniform_ordered_weights();
    independent_uv_receipts();
    {
        scene_source::WorldNormalPrefixPlan plan;
        constexpr std::array<scene_source::WorldNormalPrefixPlan::Weight,4> weights{{
            {.5f,0.f,.125f,.125f},{.25f,.125f,.0625f,0.f},{.125f,.25f,.5f,0.f},{0.f,.125f,.25f,.5f}}};
        append_weights(plan,3,[&](unsigned i){return weights[i];});
        append_weights(plan,1,[&](unsigned){return weights[3];});
        plan.seal();
        // Simulate a stopped first builder with a second independent reader.
        const scene_source::WorldNormalPrefix *winner=nullptr;
        const auto final=plan.resolve(1,[&](std::size_t group){if(!group)winner=plan.resolve(1).data();});
        require(winner==final.data(),"normal prefix cold readers did not share the publication");
        require(plan.active_rows(0,1).empty() && plan.active_rows(0,3).size()==3 &&
                plan.active_rows(0,1).empty() && plan.active_rows(1,1).data()==winner,
                "normal prefix presence did not respect group and raster lengths");
        const auto explicit_plan=scene_source::WorldNormalPrefixPlan::explicit_rows(
            {{},{},{.5f,{.5f,0,0,0}}});
        require(explicit_plan->active_rows(0,3).size()==3 && explicit_plan->active_rows(0,2).empty(),
                "explicit prefix leaked across a shorter raster window");
        std::array<float,5> prefix{1,0,0,0,0};
        for(unsigned i=0;i<weights.size();++i) {
            const auto &row=i<3 ? plan.resolve(0)[i] : final[0];
            require(bits(row.residual)==bits(prefix[0]),"normal residual differs from source stream");
            for(unsigned j=0;j<4;++j)require(bits(row.blend[j])==bits(prefix[j+1]),"normal blend differs from source stream");
            const auto &w=weights[i];const auto remain=1.f-(((w[0]+w[1])+w[2])+w[3]);
            prefix[0]*=remain;for(unsigned j=0;j<4;++j)prefix[j+1]=prefix[j+1]*remain+w[j];
        }
    }
    selected_uv_layout();
    lazy_shape_order();
    prepare();
    auto cpu=start(stack,10,120000);
    constexpr unsigned retired_bucket_bytes=32768, native_frame_bytes=16;
    constexpr std::uint8_t bucket_pattern=0xa5;
    auto *const retired_buckets=g_ram+stack-native_frame_bytes-retired_bucket_bytes;
    std::fill_n(retired_buckets,retired_bucket_bytes,bucket_pattern);
    at1_scene_lists::model_pass(cpu,entry,0);
    check_result(cpu,stack,false);
    require(std::all_of(retired_buckets,retired_buckets+retired_bucket_bytes,
                        [=](std::uint8_t byte){return byte==bucket_pattern;}),
            "retired bucket workspace was written");

    prepare();
    cpu=start(stack,10,120000,unloaded);
    at1_scene_lists::model_pass(cpu,entry,0);
    require(cpu.pc==done && cpu.r[29].w[0]==stack,"unloaded range did not return");
    require(draws.empty() && cameras==0,"unloaded range reached model submission");

    // A background/foreground pair enters the sorted pass but has no depth
    // keys. Preempt the very first skip after the range was normalized.
    for(unsigned from:{0x1502a0u,0x1502b0u}) {
        prepare();
        slice=true;
        cpu=start(stack,2,0,object(8));
        auto &pass=at1_model_collection::begin(thread,stack,done,{object(8),2},0);
        pass.ordinal=from==0x1502a0u ? 1 : 2;
        at1_scene_lists::model_pass(cpu,from,0);
        require(cpu.pc==(0x150304|kUnwind) && pass.ordinal==1,"depth scan restarted after its first skip");
        cpu.budget=0;
        at1_scene_lists::model_pass(cpu,cpu.pc&~kUnwind,0);
        require(pass.ordinal==2 && pass.entries.empty() && pass.next_depth==1,
                "depth scan made no progress across short slices");
    }

    prepare();
    cpu=start(stack,10,38);
    slice=edit_materials=suspend_draw=true;
    at1_scene_lists::model_pass(cpu,entry,0);
    require(cpu.pc==(0x150628|kUnwind),"active model range did not suspend");
    // Interleave a second guest thread before the first collection resumes.
    // Its empty pass uses the same continuation PCs but a distinct owner.
    thread=2;
    auto nested=start(second_stack,10,38,unloaded);
    at1_scene_lists::model_pass(nested,entry,0);
    require(nested.pc==(0x150628|kUnwind),"second collection did not suspend");
    roundtrip();
    nested.budget=120000;
    at1_scene_lists::model_pass(nested,nested.pc&~kUnwind,0);
    require(nested.pc==done && nested.r[29].w[0]==second_stack,"second collection corrupted resume");

    thread=1;
    bool checkpointed_draw=false, checkpointed_order=false;
    for(unsigned i=0;cpu.pc!=done;++i) {
        require(i<1000,"collection stuck while resuming");
        auto pc=cpu.pc&~kUnwind;
        cpu.budget=997;
        if(pc==0x150170) {
            const auto *active=at1_model_collection::find(thread,cpu.r[29].w[0]);
            require(active!=nullptr,"model admission lost its continuation");
            // End each remaining active admission at a native boundary. The
            // two unsorted records then leave one depth-key iteration to run.
            cpu.budget=active->ordinal<8 ? 1 : 50;
        }
        if(pc==0x150304 && !checkpointed_order) {
            roundtrip();
            checkpointed_order=true;
        }
        if(pc==draw_yield) {
            require(cpu.r[31].w[0]==0x15040c,"wrong continuation after a suspended draw");
            roundtrip();
            checkpointed_draw=true;
            pc=cpu.r[31].w[0];
        }
        at1_scene_lists::model_pass(cpu,pc,0);
    }
    require(checkpointed_draw && checkpointed_order,"checkpoints did not exercise material and order continuations");
    check_result(cpu,stack,true);
    slice=edit_materials=false;
    prepare();
    recycle_model=true;
    cpu=start(stack,10,120000);
    at1_scene_lists::model_pass(cpu,entry,0);
    require(draws==std::vector<unsigned>({8,9,2,1,0,3,4}),"retired sorted draw reused a live address");
    recycle_model=false;
    draws.clear();
    cpu=start(stack,10,120000);
    at1_scene_lists::model_pass(cpu,entry,0);
    require(draws==std::vector<unsigned>({8,9,2,1,0,3,4,5}),"new model never joined the next collection");
    check_ordered_positions();
    check_depth_bucket_quantization();
    std::puts("Native model collection, callback resume, thread interleave, and checkpoints PASS");
    return 0;
} catch(const std::exception &error) { std::fprintf(stderr,"%s\n",error.what()); return 1; }
