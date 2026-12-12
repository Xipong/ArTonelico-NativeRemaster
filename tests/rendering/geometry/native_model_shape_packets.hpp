// Included after the existing Clip fixture helpers; generated source stays private.
namespace ps2 {
void shape_call(Cpu&, unsigned);
void resident_call(Cpu&, unsigned);
void breakpoint(Cpu&, unsigned) { throw std::runtime_error("unexpected source break"); }
}
#include "shape_packet_aot.inc"

namespace {
constexpr unsigned packet_context=0x1c00000, packet_buffer=0x1c01000;
constexpr unsigned shape_node=0x1c02000, shape_state=0x1c02100;
constexpr unsigned shape_indices=0x1c02200, shape_packet_ids=0x1c02300;
constexpr unsigned sdk_programs=0x1c02400, sdk_packet_header=0x1c02500, mesh_payload=0x1c02600;
unsigned begins{}, ends{}, flushes{};
struct SourceBatch {unsigned descriptor{},count{},phase{};bool flush{};std::vector<unsigned> indices;};
std::vector<SourceBatch> source_batches_seen;
unsigned source_phase{};
bool collecting_source{};
std::vector<scene_source::WorldDraw> resident_draws;
std::size_t resident_publications{};
std::vector<std::shared_ptr<const at1_geometry::WorldBatchLease>> resident_rosters;
}

namespace ps2 {
void shape_call(Cpu &c, unsigned address) {
    switch(address) {
    case 0x3370e8: return source_capacity::run(c);
    case 0x337110: if(collecting_source)++source_phase;return source_reset::run(c);
    case 0x337158: return source_check::run(c);
    case 0x337180: return source_available::run(c);
    case 0x3371d0: return source_input::run(c);
    case 0x337248: return source_output::run(c);
    case 0x337540:
        source_batches_seen.push_back({c.r[4].w[0],c.r[5].w[0],source_phase,c.r[6].w[0]!=0,{}});
        c.r[4].w[0]=2;source_input::run(c);break;
    case 0x3375e8:
        source_batches_seen.back().indices.push_back(0);
        c.r[4].w[0]=4;source_input::run(c);break;
    case 0x3373a8:
        for(unsigned i=0;i<c.r[6].w[0];++i)source_batches_seen.back().indices.push_back(c.r[5].w[0]+i);
        c.r[4].w[0]=4*c.r[6].w[0];source_input::run(c);break;
    case 0x32e6e8: case 0x32e730: break;
    case 0x337da0: return shape_packets::run(c);
    case 0x33b998: return micro_record::run(c);
    case 0x32edb8: return upload::run(c);
    case 0x32ef80: return call_packet::run(c);
    case 0x32f710: return gif_packet::run(c);
    case 0x32fb18: return upload_count::run(c);
    case 0x32e4c0:
        ++begins; store(g_ram+0xa83710,packet_context);
        store(g_ram+packet_context+8,packet_buffer);
        store(g_ram+packet_context+12,128u); break;
    case 0x32e538: ++ends; break;
    case 0x32eb28: ++flushes; break;
    default: throw std::runtime_error("unexpected Shape or SDK boundary: "+std::to_string(address));
    }
    c.r[2].d[0]=0; c.pc=c.r[31].w[0];
}
void resident_call(Cpu &c,unsigned address) {
    if(address==0x337da0)return hip_scene::submission(c);
    throw std::runtime_error("unexpected persistent model game callback");
}
}

namespace {
void clip_to_packets(float x, bool rejected) {
    // Reuse the source camera/common/Clip chain and its independently checked result.
    clip_guardband(x,1,rejected);
    constexpr unsigned micro=0x1b10000;
    // The same record which Clip wrote is exposed by the exact chunk accessor.
    const unsigned chunk=micro-16;
    store(g_ram+chunk+12,1u);store(g_ram+micro+12,0u);
    std::memset(g_ram+shape_node,0,0x800);
    std::memset(g_ram+packet_buffer,0x6d,0x400);
    store(g_ram+shape_node+24,shape_state);store(g_ram+shape_state+12,chunk);
    store(g_ram+shape_state+48,0u);store(g_ram+shape_state+52,shape_indices);
    store(g_ram+shape_state+56,shape_packet_ids);store(g_ram+shape_indices,~0u);
    store(g_ram+shape_packet_ids,0x1234u);
    store(g_ram+0xa83708,sdk_programs);store(g_ram+0xa8370c,1u);
    store(g_ram+sdk_programs+28,sdk_packet_header);store(g_ram+sdk_programs+32,0x1234u);
    store(g_ram+sdk_packet_header,mesh_payload);
    store(g_ram+0xa83758,0u);
    // Exact default V4_32, no fixed NUM override, interrupts off.
    store(g_ram+0x8be348,12u);store(g_ram+0x8be34c,0u);
    store(g_ram+0x8be350,~0u);store(g_ram+0x8be354,0u);
    const std::vector<std::uint8_t> matrix_data(g_ram+micro+16,g_ram+micro+144);
    const std::vector<std::uint8_t> state_data(g_ram+shape_state,g_ram+shape_state+64);
    begins=ends=flushes=0;
    Cpu c{};c.budget=10000000;c.r[4].w[0]=shape_node;c.r[5].w[0]=3;
    c.r[29].w[0]=sp;c.r[31].w[0]=0x14f410;
    shape_callback::run(c);
    check(c.pc==0x14f410&&c.r[2].w[0]==0,"Shape callback return");
    check(begins==1&&ends==1&&flushes==1,"controlled sink ownership");
    const unsigned bytes=ld32(packet_context+8)-packet_buffer;
    check(bytes==(rejected?32u:64u),"original Shape packet extent");
    check(ld32(packet_buffer)==0x30000002u,"opening GIF DMA REF");
    check(ld32(packet_buffer+4)==0xa837b0u,"opening GIF template reference");
    check(ld32(packet_buffer+8)==0u&&ld32(packet_buffer+12)==0x50000002u,"opening DIRECT command");
    const unsigned closing=packet_buffer+(rejected?16u:48u);
    check(ld32(closing)==0x30000002u&&ld32(closing+4)==0xa837d0u,"closing GIF DMA REF");
    check(ld32(closing+8)==0u&&ld32(closing+12)==0x50000002u,"closing DIRECT command");
    if(!rejected) {
        check(ld32(packet_buffer+16)==0x30000008u,"visible mesh uploads eight qwords");
        check(ld32(packet_buffer+20)==micro+16,"upload references Clip record matrix");
        check(ld32(packet_buffer+24)==0x01000101u,"original VIF STCYCL");
        check(ld32(packet_buffer+28)==0x6c080000u,"original V4_32 UNPACK");
        check(ld32(packet_buffer+32)==0x50000000u&&ld32(packet_buffer+36)==mesh_payload,"actual mesh DMA CALL");
        check(ld32(packet_buffer+40)==0u&&ld32(packet_buffer+44)==0u,"mesh CALL padding");
    }
    check(ld32(micro+8)==unsigned(rejected),"Shape changed Clip visibility result");
    check(!std::memcmp(matrix_data.data(),g_ram+micro+16,128),"Shape changed matrix payload");
    check(!std::memcmp(state_data.data(),g_ram+shape_state,64),"Shape changed own metadata");
    check(ld32(packet_context+12)==128-bytes/16,"actual packet capacity accounting");
    check(ld32(packet_buffer+bytes)==0x6d6d6d6du,"writer exceeded packet extent");
}

constexpr unsigned authored_shape=0x1d00000,authored_part=authored_shape+16,authored_section=authored_shape+32;
constexpr unsigned common_source=0x1b20000,micro_state=0x1c05000,program_table=0x1c05100;
void translate_model(float x) {
    constexpr unsigned state=0x1c07000,joints=0x1c07100;
    const auto clip=ld32(shape_state+12);
    hip_pose::store(state,joints);hip_pose::store(state+4,clip);
    hip_pose::store(state+8,0u);
    hip_pose::store(joints+8,0u);hip_pose::store(joints+12,1u);
    hip_pose::store(joints+32,scene_source::Vector{});
    hip_pose::store(joints+48,scene_source::Vector{1,1,1,0});
    hip_pose::store(joints+68,~0u);
    const auto &channels=hip_pose::joint_channels(joints);
    auto local=channels.rows[0].local;
    local.translation={x,0,0,1};
    channels.replace(0,local);
    hip_pose::update_hierarchy(state,0);
}
std::vector<unsigned> model_source(unsigned kind,const std::vector<unsigned> &counts,bool coefficients=false) {
    at1_geometry::world_resources.clear();hip_scene::reset_source(true);
    std::memset(g_ram+authored_shape,0,0x30000);
    std::memset(g_ram+shape_state,0,0x800);
    std::memset(g_ram+common_source,0,832);
    store(g_ram+authored_shape+12,1u);store(g_ram+authored_part+12,1u);
    store(g_ram+authored_section+4,unsigned(counts.size()));
    if(coefficients) {
        store(g_ram+authored_section+28,4u);store(g_ram+authored_section+12,1u);
        for(unsigned i=0;i<16;++i)store(g_ram+authored_section+48+4*i,bits(float(i)/16.f));
        constexpr unsigned texture=0x1c04000;
        std::memset(g_ram+texture,0,128);
        store(g_ram+texture+16,std::uint64_t(0x12345));store(g_ram+texture+24,std::uint64_t(6));
        store(g_ram+shape_state+4,texture);
    }
    store(g_ram+shape_state,authored_shape);store(g_ram+shape_state+16,202u);
    store(g_ram+shape_state+52,shape_indices);store(g_ram+shape_indices,~0u);
    store(g_ram+shape_state+56,shape_packet_ids);store(g_ram+shape_packet_ids,0u);
    constexpr unsigned hierarchy=0x1b0fff0,record=hierarchy+16;
    store(g_ram+hierarchy+12,1u);store(g_ram+record+8,0u);store(g_ram+record+12,0u);
    store(g_ram+shape_state+12,hierarchy);store(g_ram+shape_node+24,shape_state);
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    std::memcpy(g_ram+record+16,&identity,64);std::memcpy(g_ram+record+80,&identity,64);
    std::memcpy(g_ram+common_source,&identity,64);std::memcpy(g_ram+common_source+64,&identity,64);
    for(unsigned i=0;i<4;++i)std::memcpy(g_ram+common_source+128+16*i,identity[i].data(),16);
    store(g_ram+common_source+224,bits(1));store(g_ram+common_source+228,bits(1));
    store(g_ram+common_source+232,bits(1));store(g_ram+common_source+236,bits(32768));
    store(g_ram+micro_state+32,0u);store(g_ram+micro_state+36,program_table);
    store(g_ram+micro_state+40,program_table+4);store(g_ram+program_table+4,0u);
    store(g_ram+micro_state+44,common_source);store(g_ram+micro_state+52,1u);
    store(g_ram+program_table,hip_scene::programs[0]);
    auto cursor=authored_section+48+(coefficients?64u:0u);std::vector<unsigned> descriptors;
    for(unsigned m=0;m<counts.size();++m) {
        const auto count=counts[m];descriptors.push_back(cursor);
        store(g_ram+cursor+4,16u*count);store(g_ram+cursor+8,kind);store(g_ram+cursor+12,count);
        for(unsigned i=0;i<count;++i) {
            const scene_source::Vector local{float(i),float(m),float(i%7),.1f};
            const scene_source::Vector normal{0,0,1,.2f};
            const scene_source::Vector uv{float(i)/16.f,float(m)/8.f,.15f,.05f};
            const scene_source::Vector extra{.5f,.6f,.7f,.8f};
            std::memcpy(g_ram+cursor+16+16*i,local.data(),16);
            std::memcpy(g_ram+cursor+16+16*(count+i),normal.data(),16);
            std::memcpy(g_ram+cursor+16+16*(2*count+i),uv.data(),16);
            std::memcpy(g_ram+cursor+16+16*(3*count+i),extra.data(),16);
        }
        cursor+=16+64*count;
    }
    store(g_ram+authored_part+4,(cursor-authored_part-16)/4);
    Cpu c{};c.budget=1000000;c.r[4].w[0]=shape_state;c.r[5].w[0]=0;c.r[31].w[0]=0x337d68;
    hip_scene::author_part(c);check(c.pc==0x337d68&&ld32(shape_packet_ids)==authored_part,"source load preparation");
    return descriptors;
}
void check_culled_shape_registration() {
    const auto descriptors=model_source(3,{6},true);
    constexpr unsigned record=0x1b10000,texture=0x1c04000;
    const auto vertex=descriptors.front()+16;
    const auto vertex_word=ld32(vertex),material_word=ld32(texture+16);
    const auto matrix_word=ld32(record+16);
    const auto unused=common_source+8;
    const auto unused_word=ld32(unused);
    bool unused_read=false;
    defer_ram_write(unused,4,[&](std::uint8_t *out) {
        std::memcpy(out,&unused_word,sizeof(unused_word));unused_read=true;
    });
    bool vertex_read=false,material_read=false,matrix_read=false;
    defer_ram_write(record+16,4,[&](std::uint8_t *out){std::memcpy(out,&matrix_word,4);matrix_read=true;});
    defer_ram_write(vertex,4,[&](std::uint8_t *out){std::memcpy(out,&vertex_word,4);vertex_read=true;});
    defer_ram_write(texture+16,4,[&](std::uint8_t *out){std::memcpy(out,&material_word,4);material_read=true;});
    st32(shape_packet_ids,0);st32(shape_state+60,1);st32(record+8,1);
    Cpu c{};c.r[4].w[0]=shape_state;c.r[31].w[0]=0x337d68;c.budget=1000000;
    hip_scene::author_part(c);hip_scene::cached_prepare(c);
    check(c.pc==0x337d68 && !c.r[2].w[0] && ld32(shape_packet_ids)==authored_part && !ld32(shape_state+60),
          "cold Shape registration lost its source table or cache flag");
    hip_scene::bind_micro(micro_state);
    check(!unused_read && ld32(unused)==unused_word && unused_read,"Common binding observed unused ZW lanes");
    resident_draws.clear();hip_scene::draw(c,shape_state);
    check(!vertex_read && !material_read && !matrix_read && resident_draws.empty(),"a hidden Shape observed visual inputs");
    // A visible row without a selected mesh still authors Blend for its successor.
    constexpr unsigned blend=0x1c06000;
    st32(record+8,0);st32(record+12,~0u);st32(shape_indices,blend);
    hip_scene::draw(c,shape_state);
    check(hip_scene::binding.blend==blend && !matrix_read && !vertex_read && !material_read,
          "an empty selection lost its Blend write or demanded a draw");
    hip_scene::binding.coefficients.fill(0);
    hip_scene::inherit_part(shape_state,0);
    check(hip_scene::binding.coefficients==std::array{authored_section+48,authored_section+64,
          authored_section+80,authored_section+96} && !vertex_read && !material_read,
          "resuming a preceding Shape required its mesh or lost its Common coefficient slots");
    const auto coefficient=authored_section+64;
    const auto held_word=ld32(coefficient);
    bool coefficient_read=false;
    defer_ram_write(coefficient,4,[&](std::uint8_t *out) {
        std::memcpy(out,&held_word,sizeof(held_word));coefficient_read=true;
    });
    const auto part=hip_scene::prepare_part(shape_state,0);
    check(vertex_read && !material_read && !coefficient_read && part->layout->materials.empty(),
          "geometry demand observed an unrelated material or Common coefficient");
    check(ld32(coefficient)==held_word && coefficient_read,"geometry preparation lost deferred Common bytes");
    st32(record+12,0);hip_scene::draw(c,shape_state);
    check(matrix_read && material_read && !resident_draws.empty(),"first visible Shape did not publish its complete material and mesh");
}
void compare_batches(unsigned kind,const std::vector<unsigned> &counts) {
    const auto descriptors=model_source(kind,counts);
    source_batches_seen.clear();source_phase=0;collecting_source=false;
    Cpu c{};c.budget=10000000;c.r[29].w[0]=sp;c.r[31].w[0]=0x14f410;
    c.r[4].w[0]=202;c.r[5].w[0]=250;source_capacity::run(c);source_reset::run(c);
    collecting_source=true;
    for(unsigned i=0;i<descriptors.size();++i) {
        c.r[4].w[0]=descriptors[i];c.r[5].w[0]=unsigned(i+1==descriptors.size());
        source_batches::run(c);check(c.pc==0x14f410&&c.r[2].w[0]==0,"retail batch owner result");
    }
    collecting_source=false;
    const auto prepared=hip_scene::prepare_part(shape_state,0);
    check(prepared->meshes.size()==source_batches_seen.size(),"resident source batch count");
    std::array<float,5> prefix{1,0,0,0,0};
    std::array<scene_source::Vector,2> history{};unsigned history_count=0;
    for(unsigned m=0;m<prepared->meshes.size();++m) {
        const auto &mesh=prepared->meshes[m];const auto &original=source_batches_seen[m];
        check(mesh.source_geometry->vertex_view && mesh.source_geometry->vertices.empty(),
              "HiP input still expanded a private vertex array");
        if(mesh.geometry)check(mesh.geometry->vertex_view==mesh.source_geometry->vertex_view &&
              mesh.geometry->vertices.empty(),"raster and full source tail do not share authored rows");
        check(mesh.address==original.descriptor&&mesh.buffer==original.phase,"source descriptor and continuation phase");
        check(original.indices.size()==original.count,"retail local transfer count");
        auto raster=original.count;
        if(kind==1||kind==6)raster-=raster%2;
        else if(kind==3)raster-=raster%3;
        else if((kind==4||kind==5)&&raster<3)raster=0;
        else if(kind==2&&raster<2)raster=0;
        check(bool(mesh.geometry)==bool(raster),"incomplete source primitive admission");
        if(raster) {
            check(mesh.geometry->count==raster,"resident raster extent");
            check(mesh.geometry->guard_count==history_count&&mesh.geometry->guard_positions()==history,"source clip history");
        }
        const auto full_prefix=mesh.source_geometry->normal_rows();
        const auto raster_prefix=mesh.geometry ? mesh.geometry->normal_rows() : std::span<const scene_source::WorldNormalPrefix>{};
        const auto decoded=hip_scene::geometry(original.descriptor);
        for(unsigned i=0;i<original.count;++i) {
            const auto &vertex=decoded->vertices[original.indices[i]];
            check(full_prefix[i].residual==prefix[0]&&full_prefix[i].blend==scene_source::Vector{prefix[1],prefix[2],prefix[3],prefix[4]},"source full prefix including raster tail");
            if(i<raster) {
                const auto &actual=mesh.geometry->vertex(i);
                check(actual.local==vertex.local&&actual.normal==vertex.normal&&actual.uv==vertex.uv&&actual.q==vertex.q&&actual.uv_w==vertex.uv_w&&actual.extra==vertex.extra,"source local streams");
                check(raster_prefix[i].residual==prefix[0]&&raster_prefix[i].blend==scene_source::Vector{prefix[1],prefix[2],prefix[3],prefix[4]},"source sequential normal prefix");
            }
            history[1]=history[0];history[0]=vertex.local;history_count=std::min(2u,history_count+1);
            const std::array<float,4> w{vertex.local[3],vertex.normal[3],vertex.q,vertex.uv_w};
            const float remaining=1.f-(((w[0]+w[1])+w[2])+w[3]);
            prefix[0]*=remaining;for(unsigned j=0;j<4;++j)prefix[j+1]=prefix[j+1]*remaining+w[j];
        }
    }
    for(unsigned i=0;i<100;++i)check(hip_scene::prepare_part(shape_state,0)==prepared,"unchanged model read its vertex resource again");
}
bool collect_resident(Cpu&,unsigned,const scene_source::WorldDraw &draw) {
    check(scene_source::valid(draw),"invalid source draw reached the renderer");
    ++resident_publications;
    resident_draws.push_back(draw);
    return true;
}
bool collect_model_group(Cpu&,unsigned,at1_geometry::WorldModelBatch &&group) {
    check(group.size(),"empty HiP group reached the renderer");
    ++resident_publications;
    for(unsigned i=0;i<group.size();++i) {
        auto draw=group[i];
        check(scene_source::valid(draw),"invalid grouped source draw reached the renderer");
        resident_draws.push_back(std::move(draw));
    }
    return true;
}
bool collect_model_roster(Cpu&,unsigned,const std::shared_ptr<const at1_geometry::WorldBatchLease> &lease,
                          const scene_source::Camera &camera,std::uint64_t frame) {
    check(bool(lease) && frame==camera.sample,"HiP retained group lost its source frame");
    resident_rosters.push_back(lease);
    ++resident_publications;
    for(const auto &row:lease->draws()) {
        auto draw=*row;
        draw.resolve_joint_model();
        draw.source.camera=camera;
        draw.frame=frame;
        check(scene_source::valid(draw),"invalid retained model draw reached the renderer");
        resident_draws.push_back(std::move(draw));
    }
    return true;
}
bool collect_uv(Cpu&,unsigned,const std::shared_ptr<scene_source::WorldUvValue>&) {return true;}
void retained_parameters() {
    (void)model_source(4,{3});
    constexpr unsigned record=0x1b10000,blend_source=0x1c06000;
    const auto select=[&](unsigned program) {
        st32(program_table,hip_scene::programs[program]);hip_scene::bind_micro(micro_state);
    };
    const auto sample=[](unsigned phase) {
        const auto value=hip_scene::binding.uv.sample(28+phase,1);
        check(value->source_snapshot()->kind==scene_source::WorldUvExpression::Kind::constant,"literal UV parameter became a vertex dependency");
        return scene_source::world_uv_words(value).value();
    };
    select(8);
    const auto literal=hip_scene::binding.uv.sample(28,1);
    for(unsigned frame=2;frame<242;++frame)
        check(hip_scene::binding.uv.sample(28,frame)==literal,"unchanged UV parameter allocated a new lease");
    check(!literal->frame&&!literal->source_snapshot()->frame,"literal parameter invented a source camera sample");
    check(literal->source_snapshot()->interpolate_literal&&literal->source_snapshot()->resource==common_source+192&&
          !hip_scene::binding.uv.sample(118,1)->source_snapshot()->interpolate_literal,
          "raw words were confused with continuous Common parameters");
    for(unsigned phase=40;phase<90;++phase)
        check(sample(phase)==hip_scene::UvWord{},
              "initial parameter padding is not zero");
    const scene_source::Matrix normal{{{0,1,0,2},{-1,0,0,3},{0,0,1,4},{0,0,0,1}}};
    const scene_source::Basis lights{{{1,2,3,4},{5,6,7,8},{9,10,11,12}}};
    const scene_source::Basis transformed{{{5,6,7,10},{-1,-2,-3,-1},{9,10,11,16}}};
    std::array<scene_source::Matrix,4> blends;
    for(unsigned m=0;m<4;++m)for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row)
        blends[m][col][row]=float(100*m+10*col+row)+.25f;
    std::memcpy(g_ram+record+80,&normal,sizeof normal);
    std::memcpy(g_ram+common_source+256,&lights,sizeof lights);
    std::memcpy(g_ram+blend_source,&blends,sizeof blends);st32(shape_indices,blend_source);
    Cpu c{};c.budget=10000000;c.r[29].w[0]=sp;c.r[31].w[0]=0x14f410;
    for(const auto program:{3u,4u}) {
        select(program);c.r[4].w[0]=shape_node;c.r[5].w[0]=3;resident_callback::run(c);
        check(hip_scene::binding.uv.saved_lights()==transformed,"source light and normal parameters");
    }
    at1_geometry::world_resources.release(blend_source,sizeof blends);
    std::memset(g_ram+blend_source,0x7f,sizeof blends);st32(shape_indices,~0u);
    std::memset(g_ram+common_source+256,0,sizeof lights);
    select(8);c.r[4].w[0]=shape_node;c.r[5].w[0]=3;resident_callback::run(c);
    check(hip_scene::binding.blend_values==blends&&hip_scene::binding.uv.saved_lights()==transformed,
          "inherited parameters reread a changed or released source");
    const auto verify=[&] {
        for(unsigned phase=0;phase<90;++phase) {
            hip_scene::UvWord expected{};
            if(phase<40)expected=hip_scene::uv_word(g_ram+common_source+192+16*phase);
            else if(phase>=44&&phase<60)expected=hip_scene::uv_word(blends[(phase-44)/4][(phase-44)%4].data());
            else if(phase>=75&&phase<78)expected=hip_scene::uv_word(transformed[phase-75].data());
            check(sample(phase)==expected,
                  "continuation phase resolved the wrong source owner");
        }
        for(unsigned phase=90;phase<1100;++phase)
            check(bool(hip_scene::binding.uv.sample(28+phase,1)->source_snapshot()),"UV continuation address was refused");
    };
    verify();
    state::Writer saved;hip_scene::source_state(saved);
    scene_source::world_epoch.fetch_add(1);hip_scene::reset_source(false);
    state::Reader restored(saved.out.data(),saved.out.size());hip_scene::source_state(restored);
    check(hip_scene::binding.epoch==scene_source::world_epoch.load(),"source state retained an old epoch");
    verify();
    // Split the live basis, retain the right column, then publish another
    // light owner before a delayed renderer resolves the first observation.
    hip_scene::binding.uv.bind_lights(lights,normal);
    hip_scene::binding.uv.literal(104,{0x80000000u,0x7fc01234u});
    const auto last=hip_scene::binding.uv.sample(105,1);
    check(hip_scene::binding.uv.sample(105,2)==last,"one light column lost its immutable lease");
    hip_scene::binding.uv.bind_lights({},normal);
    check(scene_source::world_uv_words(last)==hip_scene::uv_word(transformed[2].data()) &&
          scene_source::world_uv_words(hip_scene::binding.uv.sample(105,1))==hip_scene::UvWord{},
          "delayed UV read observed another light binding");
}
void conditional_uv_history() {
    const auto descriptors=model_source(5,{4,3});
    st32(descriptors.back()+8,3u);
    const auto part=hip_scene::prepare_part(shape_state,0);
    using UvKind=scene_source::WorldUvExpression::Kind;
    Cpu c{};c.budget=10000000;
    st32(program_table,hip_scene::programs[1]);hip_scene::bind_micro(micro_state);
    // Two consecutive publications choose opposite input banks. The triangle
    // updates the marker after the fan while the fan's anchor stays visible.
    for(const unsigned output:{322u,774u}) {
        resident_draws.clear();hip_scene::draw(c,shape_state);
        check(resident_draws.size()==2,"conditional UV fixture lost a render mesh");
        const auto vertex=hip_scene::binding.uv.sample(output+4,0)->source_snapshot();
        const auto marker=hip_scene::binding.uv.sample(118,0)->source_snapshot();
        const auto anchor=hip_scene::binding.uv.sample(119,0)->source_snapshot();
        check(vertex->kind==UvKind::stq&&vertex->geometry==part->meshes[0].source_geometry,
              "conditional UV plan used the wrong input bank");
        check(marker->literal==hip_scene::UvWord{0,bits(-1.f)}&&
              anchor->kind==UvKind::anchor&&anchor->geometry==part->meshes[0].source_geometry,
              "later marker overwrote the inherited fan anchor");
    }
    st32(program_table,hip_scene::programs[4]);hip_scene::bind_micro(micro_state);
    resident_draws.clear();hip_scene::draw(c,shape_state);
    const auto anchor=hip_scene::binding.uv.sample(119,0)->source_snapshot();
    check(anchor->kind==UvKind::anchor&&anchor->program->program==1,
          "marker-only program replaced the previous program's anchor");
}
void retained_model_hierarchy() {
    (void)model_source(4,{3},true);
    constexpr unsigned first=0x1b10000,second=first+144,header=first-16;
    std::memcpy(g_ram+second,g_ram+first,144);
    st32(header+12,2);
    st32(shape_indices+4,~0u);
    st32(second+16+48,bits(8));
    hip_scene::bind_micro(micro_state);
    Cpu c{};c.budget=10000000;
    const auto draw_shape=[&] {
        resident_draws.clear();
        hip_scene::draw(c,shape_state);
    };
    draw_shape();
    check(resident_draws.size()==2 && resident_draws[0].model[3][0]==0 &&
          resident_draws[1].model[3][0]==8,"Clip hierarchy lost the live pose of one record");
    const auto first_program=resident_draws[0].program,second_program=resident_draws[1].program;
    draw_shape();
    check(resident_draws.size()==2 && resident_draws[0].program==first_program &&
          resident_draws[1].program==second_program,"unchanged records republished shader parameters");
    const auto pose=hip_pose::clip_transforms(header);
    auto changed=pose->at(1);
    changed.normal[0][1]=std::bit_cast<float>(0x80000000u);
    auto rows=pose->materialize();rows[1]=changed;
    pose->publish(std::make_shared<const hip_pose::ExactClipPose>(std::move(rows)));
    draw_shape();
    check(resident_draws.size()==2 && resident_draws[0].program==first_program &&
          resident_draws[1].program!=second_program &&
          bits(resident_draws[1].program->normal[0][1])==0x80000000u &&
          bits(second_program->normal[0][1])==0,
          "dirty record lost an authored float word or replaced a clean sibling");
    const auto changed_program=resident_draws[1].program;
    st32(first+8,1);
    draw_shape();
    check(resident_draws.size()==1 && resident_draws[0].program==changed_program,
          "persistent hierarchy ignored live Clip visibility");
    st32(first+8,0);
    st32(second+12,~0u);
    draw_shape();
    check(resident_draws.size()==1 && resident_draws[0].program==first_program,
          "persistent hierarchy ignored the live Shape selector");
    st32(second+12,0);
    st32(header+12,~0u);
    draw_shape();
    check(resident_draws.empty(),"negative retail Clip count emitted a model");
    st32(header+12,2);
    draw_shape();
    check(resident_draws.size()==2 && resident_draws[0].program!=first_program,
          "Clip table resize retained an expired hierarchy");
    const auto rebuilt=resident_draws[0].program;
    at1_geometry::world_resources.release(header,16+2*144);
    draw_shape();
    check(resident_draws.size()==2 && resident_draws[0].program!=rebuilt,
          "Clip allocation reuse retained expired instance parameters");
}
void deferred_shape_joint() {
    (void)model_source(3,{1,3},true);
    st32(program_table,hip_scene::programs[3]);hip_scene::bind_micro(micro_state);
    translate_model(17);
    const auto clip=hip_pose::clip_transforms(ld32(shape_state+12));
    const auto joint=clip->shape_joint(0);
    static std::vector<at1_geometry::WorldModelBatch> batches;
    at1_geometry::world_batch_submit.store(+[](Cpu&,unsigned,at1_geometry::WorldModelBatch &&batch) {
        batches.push_back(std::move(batch));return true;
    });
    resident_rosters.clear();
    at1_geometry::world_retained_submit.store(+[](Cpu&,unsigned,const std::shared_ptr<const at1_geometry::WorldBatchLease> &lease,
                                                const scene_source::Camera &,std::uint64_t) {
        resident_rosters.push_back(lease);return true;
    });
    Cpu c{};c.budget=10000000;
    hip_scene::draw(c,shape_state);
    hip_scene::draw(c,shape_state);
    const auto bank=hip_scene::binding.uv.sample(3,0);
    const auto light=hip_scene::binding.uv.sample(103,0);
    check(batches.size()==1 && resident_rosters.size()==1 && !joint->ready() && clip->source_cache.joints.empty(),
          "Shape evaluated its hierarchy while graphics held both dynamic and settled draws");
    translate_model(41);
    const auto next=clip->shape_joint(0);
    hip_scene::draw(c,shape_state);
    check(next!=joint && !joint->ready() && !next->ready() && batches.size()==2,
          "later Shape forced a held pose or borrowed the earlier draw's transform");
    check(scene_source::world_uv_words(bank)==hip_scene::UvWord{bits(17),0} && joint->ready() && !next->ready(),
          "Bank8 word did not retain the exact pose of its original Shape");
    const auto row=batches.front()[1];
    const auto &retained=*resident_rosters.front()->draws()[1];
    check(row.model[3][0]==17 && retained.program==row.program && retained.program->model_matrix(retained.model)==row.model &&
          row.program->normal_matrix()==joint->matrices().normal && scene_source::world_uv_words(light).has_value() &&
          batches.back()[1].model[3][0]==41 && clip->source_cache.joints.empty(),
          "exact dynamic, retained or UV pose changed after a source update");
    translate_model(69);
    check(clip->at(0).world[3][0]==69,"gameplay queried the wrong pose");
    hip_scene::draw(c,shape_state);
    const auto already_solved=batches.back()[1];
    check(!already_solved.program->joint && already_solved.model[3][0]==69,
          "Shape requested a second composition of a current gameplay matrix");
    batches.clear();resident_rosters.clear();
    at1_geometry::world_batch_submit.store(collect_model_group);
    at1_geometry::world_retained_submit.store(collect_model_roster);
}
void retained_model_roster() {
    // The first short triangle list authors only material. Its successor
    // inherits that state and must remain the same raster row on material edits.
    (void)model_source(3,{1,3},true);
    hip_scene::bind_micro(micro_state);
    Cpu c{};c.budget=10000000;
    const auto draw_shape=[&] {
        resident_draws.clear();
        resident_rosters.clear();
        hip_scene::draw(c,shape_state);
        check(resident_draws.size()==2 && resident_draws[0].material_only &&
              resident_draws[0].material && resident_draws[1].geometry && !resident_draws[1].material,
              "HiP roster lost a material write or changed its order");
    };
    draw_shape();
    check(resident_rosters.empty(),"unsampled model pose entered a retained roster");
    draw_shape();
    check(resident_rosters.size()==1,"settled model did not publish its ordered roster");
    const auto original=resident_rosters.front();
    draw_shape();
    check(resident_rosters.size()==1 && resident_rosters.front()==original,
          "unchanged model rebuilt its retained draw rows");
    st64(0x1c04010,0x40023456);
    draw_shape();
    check(resident_rosters.size()==1 && resident_rosters.front()!=original &&
          resident_rosters.front()->draws()[0]!=original->draws()[0] &&
          resident_rosters.front()->draws()[1]==original->draws()[1] &&
          resident_draws[0].material->values.contexts[0].texture_value==0x40000000,
          "a material edit replaced the unchanged successor or kept a stale row");
    translate_model(8.f);
    draw_shape();
    check(resident_rosters.empty() && resident_draws[1].model[3][0]==8,
          "moving model replayed a settled pose");
    resident_rosters.clear();
}
void resident_models() {
    for(unsigned kind=0;kind<=6;++kind)
        for(const auto count:{3u,16u,49u,50u,97u,129u})compare_batches(kind,{5,count,48});
    const auto descriptors=model_source(4,{129,49,49},true);
    const auto original=hip_scene::prepare_part(shape_state,0);
    const auto first=original->meshes[0].geometry;
    at1_geometry::world_submit.store(collect_resident);
    at1_geometry::world_batch_submit.store(collect_model_group);
    at1_geometry::world_retained_submit.store(collect_model_roster);
    at1_geometry::world_uv_prepare.store(collect_uv);
    hip_scene::bind_micro(micro_state);
    resident_draws.clear();
    resident_publications=0;
    store(g_ram+0xa83740,0xdeadbeefu);
    Cpu c{};c.budget=10000000;c.r[29].w[0]=sp;c.r[31].w[0]=0x14f410;
    c.r[4].w[0]=shape_node;c.r[5].w[0]=3;resident_callback::run(c);
    check(c.pc==0x14f410&&c.r[29].w[0]==sp&&c.r[2].w[0]==0,"persistent Shape callback ABI");
    check(resident_draws.size()==original->meshes.size()&&resident_draws[0].geometry==first,"persistent Shape source geometry");
    check(resident_draws.size()>1 && resident_publications==1,
          "one ordered Shape instance published separately for each mesh");
    for(unsigned i=0;i<resident_draws.size();++i) {
        check(std::uint32_t(resident_draws[i].instance)==i+1,"source mesh placements share an instance identity");
        const auto &mesh=original->meshes[i];
        check(resident_draws[i].geometry==mesh.geometry && resident_draws[i].resource==
              ((std::uint64_t(0x80000000u|mesh.batch)<<32)|mesh.address) &&
              resident_draws[i].lifetime==original->lifetime && original->lifetime,
              "native draw did not retain the prepared resource lifetime");
    }
    for(const auto &draw:resident_draws)
        check(draw.program==resident_draws[0].program,
              "one source instance republished identical parameters for each mesh");
    check(ld32(0xa83740)==0xdeadbeefu,"native model changed the retired graphics cursor");
    const auto original_material=resident_draws[0].material;
    check(original_material&&original_material->values.contexts[0].replaces_image,"authored material decoded at load");
    st32(authored_section+48,bits(.375f));st64(0x1c04010,0x40023456);
    check(hip_scene::prepare_part(shape_state,0)==original,"animated coefficients rebuilt source geometry");
    const auto old_model=resident_draws[0].model,old_camera=resident_draws[0].program->camera;
    translate_model(8.f);st32(common_source+48,bits(12));
    resident_draws.clear();c.r[4].w[0]=shape_node;c.r[5].w[0]=3;resident_callback::run(c);
    check(resident_draws[0].geometry==first&&resident_draws[0].model!=old_model&&resident_draws[0].program->camera!=old_camera,"camera and pose rebuilt immutable geometry");
    for(unsigned i=0;i<resident_draws.size();++i)
        check(resident_draws[i].geometry==original->meshes[i].geometry,"pose changed a resident geometry lease");
    check(resident_draws[0].program->coefficients[0][0]==.375f&&resident_draws[0].material!=original_material&&
          resident_draws[0].material->values.contexts[0].texture_value==0x40000000,"dirty material and coefficient parameters");
    // Native publication completes at the source boundary. A checkpoint
    // retains the model binding for the next draw after a host epoch change;
    // neither the original Shape parameters nor an old SDK cursor are used
    // as a hidden graphics continuation.
    resident_draws.clear();c={};c.budget=10000000;c.r[29].w[0]=sp;c.r[31].w[0]=0x14f410;c.r[4].w[0]=shape_state;
    const std::vector<std::uint8_t> parameters(g_ram+shape_state,g_ram+shape_state+64);
    hip_scene::submission(c);
    check(c.pc==0x14f410&&c.r[29].w[0]==sp&&!resident_draws.empty(),"native source publication did not complete");
    const auto saved_draws=resident_draws;
    state::Writer snapshot;hip_scene::source_state(snapshot);
    scene_source::world_epoch.fetch_add(1);hip_scene::reset_source(false);
    state::Reader resume(snapshot.out.data(),snapshot.out.size());hip_scene::source_state(resume);
    resident_draws.clear();c.r[4].w[0]=shape_state;hip_scene::submission(c);
    check(c.pc==0x14f410&&c.r[29].w[0]==sp&&resident_draws.size()==saved_draws.size(),"persistent source draw after state load");
    for(unsigned i=0;i<resident_draws.size();++i) {
        const auto &current=*resident_draws[i].geometry,&saved=*saved_draws[i].geometry;
        check(current.count==saved.count&&current.topology==saved.topology&&
              current.same_vertices(saved)&&current.guard_count==saved.guard_count&&
              current.guard_positions()==saved.guard_positions()&&
              resident_draws[i].lifetime!=saved_draws[i].lifetime,
              "checkpoint changed model geometry");
        check(resident_draws[i].model==saved_draws[i].model&&
              resident_draws[i].program->camera==saved_draws[i].program->camera&&
              resident_draws[i].program->coefficients==saved_draws[i].program->coefficients,
              "checkpoint changed model parameters");
    }
    check(!std::memcmp(parameters.data(),g_ram+shape_state,parameters.size())&&ld32(0xa83740)==0xdeadbeefu,
          "native checkpoint manufactured guest graphics state");
    const auto before=hip_scene::prepare_part(shape_state,0);const auto immutable=before->meshes[0].geometry;
    // A vertex edit changes only dependent immutable batches; old frames keep
    // their strong lease and do not observe mutable guest storage.
    const auto source_x=hip_scene::read<float>(descriptors[0]+16);
    st32(descriptors[0]+16,bits(source_x+2));
    const auto changed=hip_scene::prepare_part(shape_state,0);
    check(changed!=before&&changed->meshes[0].geometry!=immutable,"actual vertex edit did not publish a new lease");
    unsigned replacements=0;
    for(unsigned i=0;i<changed->meshes.size();++i)
        replacements+=changed->meshes[i].geometry!=before->meshes[i].geometry;
    check(replacements && replacements<changed->meshes.size(),"one vertex replaced unrelated geometry");
    check(immutable->vertex(0).local[0]==source_x,"source edit mutated an in-flight frame");
    // Two separated stores enclose a clean authored mesh inside the parent's
    // dirty interval. Its native value must remain reusable without a second
    // RAM watch or a full-child source snapshot.
    const auto last_x=hip_scene::read<float>(descriptors.back()+16);
    st32(descriptors.front()+16,bits(source_x+4));
    st32(descriptors.back()+16,bits(last_x+3));
    const auto separated=hip_scene::prepare_part(shape_state,0);
    for(unsigned i=0;i<separated->meshes.size();++i)
        if(separated->meshes[i].address==descriptors[1])
            check(separated->meshes[i].geometry==changed->meshes[i].geometry,
                  "separated parent writes rebuilt an unchanged native child");
    const auto last_begin=std::find_if(separated->meshes.begin(),separated->meshes.end(),
        [&](const auto &mesh){return mesh.address==descriptors.back();});
    check(last_begin!=separated->meshes.end() &&
          separated->meshes.front().geometry->vertex(0).local[0]==source_x+4 &&
          last_begin->geometry->vertex(0).local[0]==last_x+3,
          "parent-owned geometry lost a separated source update");
    // The source header belongs to the same parent proof as the streams.
    // Changing topology and shrinking the final source cannot reuse a child
    // whose old decoded layout happened to have the same starting address.
    st32(descriptors.back()+8,3);
    st32(descriptors.back()+4,16*3);
    st32(descriptors.back()+12,3);
    st32(authored_part+4,(descriptors.back()+16+64*3-authored_part-16)/4);
    const auto resized=hip_scene::prepare_part(shape_state,0);
    check(resized->meshes.back().geometry && resized->meshes.back().geometry->count==3 &&
          resized->meshes.back().geometry->topology==scene_source::WorldTopology::triangles &&
          last_begin->geometry->topology==scene_source::WorldTopology::strip,
          "parent-owned geometry reused a stale topology or count");
    // A malformed source cannot claim children outside its owned extent.
    // Such bytes would otherwise escape subsequent parent invalidation.
    const auto complete_words=ld32(authored_part+4);
    st32(authored_part+4,complete_words-16);
    bool rejected_extent=false;
    try {(void)hip_scene::prepare_part(shape_state,0);}
    catch(const std::runtime_error &) {rejected_extent=true;}
    check(rejected_extent,"native part accepted an unowned child payload");
    st32(authored_part+4,complete_words);
    check(hip_scene::prepare_part(shape_state,0)->meshes.back().geometry->count==3,
          "restored part extent did not recover its owned geometry");
    const auto lifetime=resized->lifetime;
    at1_geometry::world_resources.release(authored_shape,0x30000);
    const auto reloaded=hip_scene::prepare_part(shape_state,0);
    check(reloaded!=resized && reloaded->lifetime && reloaded->lifetime!=lifetime,
          "allocation reuse retained model identity");
    // An empty source section still owns its material; it has no vertices
    // or primitive tail to reconstruct just to preserve that state change.
    (void)model_source(4,{},true);hip_scene::bind_micro(micro_state);
    resident_draws.clear();
    c={};c.budget=10000000;c.r[29].w[0]=sp;c.r[31].w[0]=0x14f410;
    c.r[4].w[0]=shape_node;c.r[5].w[0]=3;resident_callback::run(c);
    check(resident_draws.size()==1&&resident_draws[0].material_only&&
          !resident_draws[0].geometry&&!resident_draws[0].program&&
          scene_source::valid(resident_draws[0]),"empty section lost its source material");
    // A singleton Shape owns the same typed mesh, clip and parameter
    // bindings as a larger ModelBatch, including a material-only section.
    at1_geometry::world_submit.store(nullptr);
    resident_draws.clear();
    c.r[4].w[0]=shape_node;c.r[5].w[0]=3;resident_callback::run(c);
    check(resident_draws.size()==1 && resident_draws[0].material_only,"singleton required a generic World ticket");
    retained_parameters();
    conditional_uv_history();
    retained_model_hierarchy();
    retained_model_roster();
    deferred_shape_joint();
    check_culled_shape_registration();
    at1_geometry::world_submit.store(nullptr);at1_geometry::world_material.store(nullptr);
    at1_geometry::world_batch_submit.store(nullptr);
    at1_geometry::world_retained_submit.store(nullptr);
    at1_geometry::world_uv_prepare.store(nullptr);
}
}

