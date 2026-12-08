#include "at1_battle_particle_binding.hpp"
#include "at1_battle_particle_ingress.hpp"
#include "at1_field_camera.hpp"
#include "at1_geometry.hpp"
#include <cassert>
#include <iterator>

namespace binding=ps2::at1_battle_particle_binding;
namespace ingress=ps2::at1_battle_particle_ingress;
namespace world=ps2::scene_source;
namespace ps2 {
constexpr unsigned actor=0x1000000,context=0x1100000,packet=kScratchpadBase,stack=0x1ff0000;
constexpr unsigned pool=0x1200000,metadata=pool+binding::pool_offset,counter=0x1300000;
constexpr unsigned image=231,table=0xadeae0+320*image,matrix=0x1400000;
constexpr unsigned camera=0xc26870;
constexpr std::uint64_t texture=0x20059705dd30b740;
std::uint64_t frame=42;
std::uint64_t frame_count(){return frame;}
std::uint64_t now(){return frame*(kEeClock/60);}
std::uint32_t observed_cos{};
unsigned material_calls{},texture_calls{},palette_calls{},flushes{},submissions{},retirements{},terminal_materials{};
bool native_case{},yielding_palette{},advance_palette_request{};
world::WorldDraw submitted;
void raw_particle(Cpu &,unsigned);
void native_particle(Cpu &,unsigned,unsigned);
void project_particle(Cpu &);
void advance_physics(Cpu &);
void spawn_particle(Cpu &);
void clear_particles(Cpu &);
void matrix_product(Cpu &);
void unit_00B2(Cpu &,unsigned,unsigned);
void unit_00B3(Cpu &,unsigned,unsigned);
void unit_0003(Cpu &c,unsigned entry,unsigned) {
    if(entry==249){++material_calls;st32(0xc26520+44,c.r[5].w[0]);st32(0xc26520+48,c.r[6].w[0]);}
    else if(entry==175 || entry==92)++texture_calls;
    else if(entry==108){++palette_calls;st16(table+306,ld16(table+304));}
    else assert(false);
    if(!native_case) {
        // Only the independently executed original writer uses this output.
        const auto writer=context;
        const auto at=ld32(writer);st64(at,0x123456789abcdef0);st64(at+8,entry);
        st32(writer,at+16);st32(writer+48,ld32(writer+48)+1);
    }
    if(entry==108 && native_case && yielding_palette) {
        if(advance_palette_request)st16(table+304,ld16(table+304)+1);
        yielding_palette=false;c.pc=0x10cd80;return;
    }
    c.pc=c.r[31].w[0];
}
void unit_0001(Cpu &c,unsigned entry,unsigned) {
    if(native_case)throw std::runtime_error("native particle entered retired packet transport");
    assert(entry==259);++flushes;
    st32(context,ld32(context+4));st32(context+48,0);c.pc=c.r[31].w[0];
}
void dispatch(Cpu &c,unsigned,unsigned depth){assert(c.pc==0x10694c);unit_0001(c,259,depth);}
}

static unsigned checks{};
static void check(bool value){++checks;if(!value)throw std::runtime_error("particle source check "+std::to_string(checks));}
static void real(unsigned address,float value){st32(address,std::bit_cast<unsigned>(value));}
static constexpr world::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
static void write_matrix(unsigned address,const world::Matrix &value){std::memcpy(g_ram+address,value.data(),64);}
static world::Matrix product(const world::Matrix &a,const world::Matrix &b) {
    write_matrix(matrix,a);write_matrix(matrix+64,b);
    Cpu cpu{};cpu.budget=100000;cpu.vu0.vf[0].f[3]=1;
    set32(cpu.r[4],matrix+128);set32(cpu.r[5],matrix);set32(cpu.r[6],matrix+64);set32(cpu.r[31],0x777770);
    matrix_product(cpu);world::Matrix out;std::memcpy(out.data(),g_ram+matrix+128,64);return out;
}
static void fixture_camera(bool attached=false,bool unknown=false) {
    world::Matrix p{{{493.123f,0,0,0},{0,513.721f,0,0},{2048.f,2048.f,4096.f,1.f},{0,0,-21761.33f,0}}};
    auto v=identity;v[3]={-.271f,.319f,3.731f,1};
    write_matrix(camera,p);write_matrix(camera+64,v);
    auto combined=product(p,v);
    if(attached) {
        world::Matrix extra{{{.91f,.273f,0,0},{-.273f,.91f,0,0},{0,0,1,0},{.612f,-.315f,1.213f,1}}};
        write_matrix(matrix+256,extra);
        Cpu c{};set32(c.r[4],matrix+256);ingress::camera_model(c);
        combined=product(p,product(v,extra));
    } else if(unknown)combined[3][0]+=2.713f;
    write_matrix(camera+192,combined);
}
static void source_tick(bool attached=false,bool unknown=false) {
    fixture_camera(attached,unknown);
    world::Matrix t=identity;t[3]={.543f,-.693f,1.319f,1};
    std::memcpy(g_ram+metadata+32,t[3].data(),16);
    world::Matrix combined;std::memcpy(combined.data(),g_ram+camera+192,64);
    combined=product(combined,t);
    if(const auto extra=ld32(actor+24)) {
        world::Matrix m;std::memcpy(m.data(),g_ram+extra,64);combined=product(combined,m);
    }
    Cpu c{};c.budget=100000;c.vu0.vf[0].f[3]=1;
    set32(c.r[16],actor);set32(c.r[21],metadata);set32(c.r[18],0);set32(c.r[14],actor+176);
    for(unsigned i=0;i<4;++i)std::memcpy(c.vu0.vf[20+i].f,combined[i].data(),16);
    project_particle(c);
    check(binding::retained_slot(actor).has_value());
    check(ld32(actor+160)==ld32(actor+32) && ld32(actor+164)==ld32(actor+36) && ld32(actor+168)==ld32(actor+40));
    const auto raw=world::Vector{std::bit_cast<float>(ld32(actor+32)),std::bit_cast<float>(ld32(actor+36)),std::bit_cast<float>(ld32(actor+40)),1};
    set32(c.r[4],actor);set32(c.r[31],0x777770);advance_physics(c);
    check(binding::retained_position(actor)==raw && ld32(actor+32)!=ld32(actor+160));
}
static Cpu draw_cpu() {
    Cpu c{};c.budget=100000;c.vu0.vf[0].f[3]=1;
    set32(c.r[4],context);set32(c.r[5],actor);set32(c.r[16],actor);set32(c.r[17],context);
    set32(c.r[29],stack);set32(c.r[31],0x12f950);st64(stack,0x12f230);return c;
}
static void reset_writer() {
    std::fill_n(g_spr,kScratchpadSize,0xcd);st32(context,packet);st32(context+4,packet);st32(context+48,0);
    st32(0xc26520+44,127);material_calls=texture_calls=palette_calls=flushes=submissions=terminal_materials=0;
}

int main(int argc,char **argv){try {
    check(argc==2);std::ifstream elf(argv[1],std::ios::binary);elf.seekg(0x1000);
    check(bool(elf.read(reinterpret_cast<char*>(g_ram+0x100000),9938616)));
    at1_geometry::world_submit.store(+[](Cpu &,unsigned writer,const world::WorldDraw &draw){
        check(writer==context && ld32(writer)==ld32(writer+4));check(world::valid(draw));submitted=draw;++submissions;return true;
    });
    at1_geometry::world_material.store(+[](Cpu &,unsigned writer,const world::WorldMaterial &){check(writer==context);++terminal_materials;return true;});
    at1_geometry::world_retire.store(+[](unsigned address,unsigned bytes){check(address==actor && bytes==192);++retirements;});
    st32(metadata,counter);st32(metadata+4,actor);st32(metadata+8,1);st32(metadata+12,0);st32(counter,30);
    st16(actor+8,image);st8(actor+12,3);st16(actor+10,1);st32(actor+4,11);
    st32(table,0);st16(table+16,4);st32(table+4,0xffffffff);st64(table+32,texture);
    st16(table+304,2);st16(table+306,1);
    st32(0xc26aa0,0);
    const auto native_draw=[&](bool yield=false) {
        const auto tex0=ld64(table+32);
        const auto palette_count=unsigned(ld16(table+16)!=0),palette_bank=unsigned(ld16(table+304));
        reset_writer();native_case=true;yielding_palette=yield;auto c=draw_cpu();native_particle(c,128,0);
        if(yield) {
            check(c.pc==0x10cd80 && submissions==0);
            // The whole native pending owner is dropped by a state load. Guest
            // stack phase + retained simulation position must be sufficient.
            const auto retained=binding::retained_position(actor);
            world::world_epoch.fetch_add(1);c.pc=c.r[31].w[0];
            native_particle(c,137,0);check(submitted.source.anchor==retained);
        }
        check(c.pc==0x12f950 && c.r[29].w[0]==stack && c.r[16].w[0]==actor && c.r[17].w[0]==context);
        check(submissions==1 && material_calls==1 && texture_calls==1 && palette_calls==palette_count && !flushes && !terminal_materials);
        check(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto b){return b==0xcd;}));
        check((*submitted.tex0&world::material_texture_fields)==(tex0&world::material_texture_fields));
        check(submitted.image_source==(world::ImageSource{table,0,0}));
        const world::PaletteSource palette=palette_count ? world::PaletteSource{
            {table,1,palette_bank},0,256,0,0,world::PaletteSource::Order::index8} : world::PaletteSource{};
        check(submitted.palette_source==palette);
        check(submitted.prim==(submitted.geometry->count==2 ? 0x176u : 0x174u));
        return submitted;
    };
    std::shared_ptr<const world::WorldGeometry> strip,rectangle;
    unsigned poses{};
    for(const float angle:{0.f,-.78f,-.432f,-.08f,.0003f,.29f,.512f,.758f})for(unsigned mode=0;mode<3;++mode) {
        ++frame;
        real(actor+32,.713f+float(mode));real(actor+36,-.391f);real(actor+40,7.333f);real(actor+44,0);
        real(actor+48,.037f);real(actor+52,-.023f);real(actor+56,.019f);real(actor+60,1);
        for(unsigned i=0;i<4;++i){st32(actor+64+4*i,80+i*11);st32(actor+80+4*i,0);st32(actor+144+4*i,0);}
        real(actor+16,angle);real(actor+20,0);real(actor+112,173.913f);real(actor+116,115.717f);
        real(actor+120,0);real(actor+124,1);for(unsigned i=0;i<4;++i)st32(actor+128+4*i,0);
        st32(actor+96,24);st32(actor+100,776);st32(actor+104,264);st32(actor+108,1016);
        st32(actor+24,0);
        if(mode==1){auto m=identity;m[0][0]=1.123f;m[1][1]=.831f;m[3]={.117f,-.213f,.317f,1};write_matrix(matrix+320,m);st32(actor+24,matrix+320);}
        source_tick(mode==1,mode==2);
        const auto source_position=binding::retained_position(actor);
        const std::array<unsigned,4> old_center{ld32(actor+176),ld32(actor+180),ld32(actor+184),ld32(actor+188)};
        reset_writer();native_case=false;observed_cos=fp::kOne;auto raw=draw_cpu();raw_particle(raw,0);
        check(raw.pc==0x12f950 && material_calls==1 && texture_calls==1 && palette_calls==1);
        const auto legacy_cos=observed_cos;
        const unsigned qwc=angle==0 ? 7 : 11;const auto start=ld32(context)-qwc*16;
        check(((ld64(start)>>47)&2047u)==(angle==0 ? 0x176u : 0x174u));
        std::uint32_t expected_color{};
        for(unsigned i=0;i<4;++i)expected_color|=(ld32(start+32+4*i)&255u)<<(8*i);
        const std::array<unsigned,2> first_uv{ld32(start+48),ld32(start+52)};
        const std::array<unsigned,2> last_uv{ld32(start+(qwc-2)*16),ld32(start+4+(qwc-2)*16)};
        constexpr unsigned capture=0x1d00000;
        const bool probe=poses==1;
        bool joined=false;
        if(probe)defer_ram_write(capture,1,[&](std::uint8_t *dst){*dst=217;joined=true;});
        const auto value=native_draw(poses%5==0);
        if(probe) {
            check(!joined);
            check(*ram_access_range(capture,1)==217 && joined);
        }
        check(value.tint==expected_color);
        check(value.uv_transform[2]==float(first_uv[0])/16.f && value.uv_transform[3]==float(first_uv[1])/16.f);
        check(value.uv_transform[0]+value.uv_transform[2]==float(last_uv[0])/16.f &&
              value.uv_transform[1]+value.uv_transform[3]==float(last_uv[1])/16.f);
        check(value.source.anchor==source_position && value.source.anchor[0]!=std::bit_cast<float>(ld32(actor+32)));
        check(std::bit_cast<unsigned>(value.particle.extent_rotation[2])==legacy_cos);
        check((std::array<unsigned,4>{ld32(actor+176),ld32(actor+180),ld32(actor+184),ld32(actor+188)})==old_center);
        auto &lease=angle==0 ? rectangle : strip;if(lease)check(lease==value.geometry);else lease=value.geometry;
        if(mode==1 && poses%5!=0)check(value.particle.camera_transform!=identity && value.model!=identity);
        if(mode==2)check(value.source.camera.view==identity && value.source.camera.identity==std::uint64_t(camera+192)<<32);
        const auto unchanged=native_draw();check(unchanged.instance==value.instance && unchanged.geometry==value.geometry);
        ++poses;
    }
    // The real source projector runs even when its later cull omits the
    // packet writer. A turn at that omitted tick must remain in the native
    // trajectory instead of joining only two rendered endpoint positions.
    st32(actor+24,0);real(actor+16,.29f);
    ++frame;real(actor+32,0);source_tick();
    const auto first=native_draw();
    const auto first_time=world::source_time_ns(now(),kEeClock);
    ++frame;real(actor+32,12);source_tick();
    const auto middle_time=world::source_time_ns(now(),kEeClock);
    // Deliberately skip native_particle for this simulated tick.
    check(first.visual_updates && std::abs(visual_state::evaluate(first,middle_time).source.anchor[0]-12)<.0001f);
    check(std::abs(visual_state::evaluate(first,first_time+(middle_time-first_time)/2).source.anchor[0]-6)<.0001f);
    auto old_numeric=first;first.visual->object->sample(old_numeric,middle_time);
    check(old_numeric.source.anchor[0]==0); // publication leases remain immutable
    ++frame;real(actor+32,0);source_tick();
    const auto final=native_draw();
    const auto final_time=world::source_time_ns(now(),kEeClock);
    const auto sample=[&](std::int64_t time){return visual_state::evaluate(final,time).source.anchor[0];};
    check(std::abs(sample(first_time))<.0001f && std::abs(sample(middle_time)-12)<.0001f);
    check(std::abs(sample(first_time+(middle_time-first_time)/2)-6)<.0001f);
    check(std::abs(sample(middle_time+(final_time-middle_time)/2)-6)<.0001f);
    check(std::abs(sample(final_time))<.0001f);
    check(visual_state::evaluate(first,final_time).source.anchor[0]==0);
    // Both the completed palette bank and image identity belong to this draw.
    // A completed palette callback can already request the next bank, while
    // relocating TEX0 must not change the source object or an older draw.
    st16(table+304,2);st16(table+306,1);advance_palette_request=true;
    const auto committed=native_draw(true);advance_palette_request=false;
    check(ld16(table+304)==3 && committed.palette_source.image.bank==2);
    st64(table+32,(texture&~(0x3fffull|(0x3fffull<<37)))|0x2340ull|(0x1980ull<<37));
    const auto relocated=native_draw();
    check(relocated.tex0!=committed.tex0 && relocated.image_source==committed.image_source);
    check(relocated.palette_source.image.bank==3 && committed.palette_source.image.bank==2);
    check(relocated.geometry==committed.geometry && relocated.instance==committed.instance);
    check(committed.tex0==texture);
    st16(table+16,0);st64(table+32,ld64(table+32)&~(63ull<<20));
    const auto direct=native_draw();
    check(direct.image_source==committed.image_source && !direct.palette_source && committed.palette_source.image.bank==2);
    st16(table+16,4);st64(table+32,texture);
    // The actual emitter birth store invalidates an occupied ring slot even
    // when all source bytes, material and source position repeat exactly.
    const auto old=submitted.instance;
    Cpu spawn{};spawn.budget=100000;set32(spawn.r[29],stack);set32(spawn.r[14],metadata);
    set32(spawn.r[22],matrix+1024);set32(spawn.r[30],0);st32(matrix+1032,0);
    st32(stack+48,metadata);st32(stack+32,matrix+1536);st32(stack+20,1);st16(matrix+1542,30);
    spawn_particle(spawn);check(ld32(counter)==30 && ld16(actor+10)==0 && ld32(actor+172)==0 && retirements);
    source_tick();const auto reused=native_draw();check(reused.instance!=old && reused.geometry==strip);
    check(reused.birth_time==world::VisualTime{world::visual_epoch,world::source_time_ns(now(),kEeClock)});
    Cpu clear{};clear.budget=100000;set32(clear.r[4],pool);set32(clear.r[31],0x777770);
    clear_particles(clear);check(retirements>=2 && ld32(counter)==0);
    std::cout<<poses<<" exact retail particle poses; "<<checks<<" source/callback/dirty/lifetime/save-resume checks passed\n";
    return 0;
} catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 1;}}
