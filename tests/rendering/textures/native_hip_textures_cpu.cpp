#include "../../fixtures/retail_ee_image.hpp"
#include "../../fixtures/ram_probe.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include "at1_hip_scene.hpp"
#include "at1_texture_manager.hpp"
#include "native_image_resources.hpp"
#include "ps2/mmi.hpp"
#include <cstdio>
#include <iostream>
#include <map>
#include <string>
#include <vector>

static void check(bool value,const char *reason) { if (!value) throw std::runtime_error(reason); }
namespace ps2 {
Cpu g_cpu{};
std::uint64_t now() { return kEeClock; }
bool preempt(Cpu &) { throw std::runtime_error("unexpected source preemption"); }
void breakpoint(Cpu &,std::uint32_t) { throw std::runtime_error("unexpected source breakpoint"); }
}
namespace proof {
using namespace ps2;
bool native_mode{};
unsigned heap{},plain_chunk{},packet_chunk{},attachment_chunk{},sdk_graphics{},allocations{},frees{};
unsigned suspend_callback{},callback_count{};
std::vector<std::array<unsigned,4>> cpu_calls;
void complete(Cpu &c,unsigned pc) {
    c.pc=native_mode && ++callback_count==suspend_callback?0xfeed0000u:pc;
}
struct Chunk { unsigned source{},bytes{};std::vector<std::uint8_t> inlined; };
std::vector<Chunk> building;
std::map<unsigned,std::vector<Chunk>> lists;
std::vector<unsigned> submitted;
unsigned next_list{},cursor{};
struct Image { scene_source::ImageSource id;unsigned width{},height{},format{};std::vector<std::uint8_t> pixels; };
std::vector<Image> published;
std::vector<std::uint64_t> retired;
bool submit(Cpu &,unsigned,const at1_tim2_transfer::Upload &value) {
    check(value.valid() && value.source.native(),"invalid native HiP source publication");
    published.push_back({{value.source.object,value.source.part,value.source.bank},value.width,value.height,value.format,
                         {value.pixels.begin(),value.pixels.end()}});return true;
}
void retire(Cpu &,std::uint64_t id) { retired.push_back(id); }
}
#include "native_hip_texture_oracle.inc"

namespace proof {
unsigned alloc(unsigned bytes) {
    const auto at=heap;heap+=(bytes+15)&~15u;check(heap<0x1300000,"fixture source heap overflow");
    std::memset(PS2_RAM+at,0,bytes);++allocations;return at;
}
void unit_008B(Cpu &c,unsigned entry,unsigned) {
    const auto return_pc=c.r[31].w[0];
    switch (entry) {
    case 77:set32(c.r[2],alloc(c.r[5].w[0]));break;
    case 68:set32(c.r[2],alloc(c.r[4].w[0]));break;
    case 73:++frees;c.r[2].d[0]=0;break;
    case 203:++sdk_graphics;building.clear();c.r[2].d[0]=0;break;
    case 207:++sdk_graphics;lists[++next_list]=building;st32(c.r[4].w[0],next_list);c.r[2].d[0]=0;break;
    case 247:++sdk_graphics;c.r[2].d[0]=0;break;
    case 298:case 303: {
        ++sdk_graphics;const auto at=ram_address::offset(c.r[4].w[0]),bytes=c.r[5].w[0]*16;
        hip_textures::address(at,bytes);
        Chunk chunk{at,bytes,{}};
        if (entry==303) chunk.inlined.assign(PS2_RAM+at,PS2_RAM+at+bytes);
        if (cursor<building.size()) building[cursor]=std::move(chunk);
        else building.push_back(std::move(chunk));
        cursor=unsigned(building.size());c.r[2].d[0]=0;break;
    }
    case 318:++sdk_graphics;st32(c.r[4].w[0],unsigned(building.size()));c.r[2].d[0]=0;break;
    case 315:++sdk_graphics;cursor=c.r[4].w[0];c.r[2].d[0]=0;break;
    case 97:++sdk_graphics;submitted.push_back(c.r[4].w[0]);c.r[2].d[0]=0;break;
    case 221:++sdk_graphics;lists.erase(c.r[4].w[0]);c.r[2].d[0]=0;break;
    case 329: {
        ++sdk_graphics;const auto at=alloc(16);st32(at+4,6720u*64);st32(at+8,(16384u-6720u)*64);set32(c.r[2],at);break;
    }
    case 333:++sdk_graphics;c.r[2].d[0]=0;break;
    case 111:case 117:case 123:
        throw std::runtime_error("native source called the retired SDK queue");
    default:throw std::runtime_error("unexpected SDK oracle entry "+std::to_string(entry));
    }
    complete(c,return_pc);
}
void unit_008A(Cpu &c,unsigned entry,unsigned) {
    check(entry==409 || entry==415,"unexpected HiP loader callback");
    cpu_calls.push_back({entry==409?0x32bd50u:0x32be00u,c.r[4].w[0],c.r[5].w[0],entry==409?c.r[6].w[0]:0});
    if(entry==409)st32(c.r[6].w[0],0x1190100);
    c.r[2].d[0]=0;complete(c,c.r[31].w[0]);
}
void unit_0013(Cpu &,unsigned,unsigned) {throw std::runtime_error("unexpected HiP source diagnostic");}
void unit_008C(Cpu &c,unsigned entry,unsigned) {
    check(entry==90 || entry==96,"unexpected source storage-sizing entry");
    // Controlled obsolete placement allocation. No test result uses this
    // address or size: source format, rectangles, REF payloads and material
    // semantics are executed by their original instruction bodies below.
    set32(c.r[2],4096);c.pc=c.r[31].w[0];
}
void unit_008D(Cpu &c,unsigned entry,unsigned) {
    if (entry==95) throw std::runtime_error("original embedded texture error "+std::to_string(c.r[4].w[0]));
    (native_mode ? extracted::native_unit_008D : extracted::oracle_unit_008D)(c,pc_unit_008D(entry));
}
void unit_008E(Cpu &c,unsigned entry,unsigned) {
    if (entry==193) throw std::runtime_error("original TIM2 texture error "+std::to_string(c.r[4].w[0]));
    if (entry==347 || entry==359) {
        const auto uid=c.r[5].d[0];
        const auto at=uid==0x0100000100020101ull ? plain_chunk :
            uid==0x0100000200020101ull ? packet_chunk : uid==0x0100000100090101ull ? attachment_chunk : 0;
        check(at!=0,"unexpected source chunk lookup");set32(c.r[2],at);complete(c,c.r[31].w[0]);return;
    }
    (native_mode ? extracted::native_unit_008E : extracted::oracle_unit_008E)(c,pc_unit_008E(entry));
}
void unit_0090(Cpu &,unsigned,unsigned) { throw std::runtime_error("native HiP reached a DMA channel"); }
void unit_00B5(Cpu &c,unsigned entry,unsigned) {
    check(entry==158,"unexpected source memset boundary");
    std::memset(PS2_RAM+ram_address::offset(c.r[4].w[0]),int(c.r[5].w[0]&255),c.r[6].w[0]);
    c.r[2].d[0]=c.r[4].d[0];c.pc=c.r[31].w[0];
}
struct Blit { unsigned width{},height{},format{},x{},y{};std::vector<std::uint8_t> pixels; };
std::vector<Blit> oracle_flush() {
    std::vector<Blit> result;
    for (const auto handle:submitted) {
        std::vector<std::uint8_t> bytes;
        for (const auto &chunk:lists.at(handle)) {
            if (chunk.inlined.empty()) bytes.insert(bytes.end(),PS2_RAM+chunk.source,PS2_RAM+chunk.source+chunk.bytes);
            else bytes.insert(bytes.end(),chunk.inlined.begin(),chunk.inlined.end());
        }
        std::uint64_t buffer{},position{},rectangle{};
        const auto u64=[&](std::size_t at) {check(at+8<=bytes.size(),"truncated original GIF field");std::uint64_t v;std::memcpy(&v,bytes.data()+at,8);return v;};
        for (std::size_t at=0;at<bytes.size();) {
            const auto tag=u64(at),regs=u64(at+8);at+=16;
            const auto loops=unsigned(tag&0x7fff),mode=unsigned((tag>>58)&3),nreg=unsigned((tag>>60)&15);
            if (mode>=2) {
                const auto size=std::size_t(loops)*16;
                check(at+size<=bytes.size(),"truncated original IMAGE payload");
                Blit blit{unsigned(rectangle&0xfff),unsigned((rectangle>>32)&0xfff),unsigned((buffer>>56)&63),
                          unsigned((position>>32)&0x7ff),unsigned((position>>48)&0x7ff),{}};
                const auto needed=hip_textures::sample_bytes(blit.width,blit.height,blit.format);
                check(needed<=size,"original upload contains an incomplete image");
                blit.pixels.assign(bytes.begin()+at,bytes.begin()+at+needed);result.push_back(std::move(blit));at+=size;
            } else {
                check(mode==0 && nreg==1 && regs==14,"unexpected original material transfer encoding");
                for (unsigned i=0;i<loops;++i,at+=16) {
                    const auto value=u64(at),reg=u64(at+8);
                    if (reg==0x50) buffer=value;
                    else if (reg==0x51) position=value;
                    else if (reg==0x52) rectangle=value;
                }
            }
        }
    }
    submitted.clear();return result;
}
}

using namespace ps2;
namespace {
constexpr unsigned object=0x1100000,configuration=0x1100040,records=0x1120000,packets=0x1140000,file=0x1180000;
std::vector<std::uint8_t> pristine;
void runtime_reset() {
    proof::heap=0x1200000;proof::building.clear();proof::lists.clear();proof::submitted.clear();proof::published.clear();proof::retired.clear();
    proof::sdk_graphics=proof::allocations=proof::frees=proof::next_list=proof::cursor=0;
    proof::suspend_callback=proof::callback_count=0;proof::cpu_calls.clear();
    hip_textures::reset();at1_geometry::world_resources.clear();source_memory_revision::replace_ram(PS2_RAM);
    at1_tim2_transfer::submit.store(proof::submit);at1_tim2_transfer::retire.store(proof::retire);
}
void restore_pristine() { std::memcpy(PS2_RAM,pristine.data(),pristine.size());runtime_reset(); }
Cpu callback(bool native,bool tim2,unsigned mode,unsigned suspend=0) {
    proof::native_mode=native;Cpu c{};c.budget=10000000;
    proof::suspend_callback=suspend;proof::callback_count=0;
    for (unsigned i=0;i<32;++i) {c.r[i].d[0]=0x123400000ull+i*0x123;c.r[i].d[1]=0x987600000ull+i;}
    c.r[0]={};set32(c.r[29],0x1f00000);set32(c.r[31],0x100088);set32(c.r[4],object);set32(c.r[5],mode);
    const auto before=c;
    const auto run=native ? tim2 ? extracted::native_unit_008E : extracted::native_unit_008D :
                           tim2 ? extracted::oracle_unit_008E : extracted::oracle_unit_008D;
    run(c,tim2 ? 0x33afe8 : 0x336d70);
    if(c.pc==0xfeed0000u) {
        check(native && suspend && proof::callback_count==suspend,"wrong source callback suspension");
        proof::suspend_callback=0;run(c,c.r[31].w[0]);
    } else check(!native || !suspend,"native source skipped its CPU callback");
    check(c.pc==0x100088 && c.r[2].d[0]==0 && c.r[29].d[0]==before.r[29].d[0],"HiP callback return ABI changed");
    for (unsigned i=16;i<=23;++i)check(c.r[i].d[0]==before.r[i].d[0] && c.r[i].d[1]==before.r[i].d[1],"HiP callback changed a saved register");
    check(c.r[30].d[0]==before.r[30].d[0],"HiP callback changed FP");
    return c;
}
void native_flush() {
    Cpu c{};c.budget=1000000;set32(c.r[29],0x1e00000);set32(c.r[31],0x100088);proof::native_mode=true;
    hip_textures::flush(c);
}
std::uint64_t tex0(unsigned format,unsigned width,unsigned height,unsigned cpsm=0) {
    return (std::uint64_t(format)<<20)|(std::uint64_t(std::bit_width(width-1))<<26)|
        (std::uint64_t(std::bit_width(height-1))<<30)|(1ull<<34)|(std::uint64_t(cpsm)<<51);
}
unsigned material_record(unsigned at,std::uint64_t texture) {
    st64(at,(1ull<<60)|4);st64(at+8,14);
    st64(at+16,texture);st64(at+24,6);
    st64(at+32,0x1234000000000021ull);st64(at+40,20);
    st64(at+48,0);st64(at+56,52);st64(at+64,0);st64(at+72,54);return at+80;
}
void pattern(unsigned at,unsigned bytes,unsigned seed) {
    for (unsigned i=0;i<bytes;++i) st8(at+i,std::uint8_t(seed+i*37+(i/3)*7));
}
// Decode the fixture's GS tags independently of the shared classifier.
constexpr bool fixture_four(unsigned format) {
    return format==0x14 || format==0x24 || format==0x2c;
}
constexpr bool fixture_indexed(unsigned format) {
    return fixture_four(format) || format==0x13 || format==0x1b;
}
unsigned embedded(unsigned at,unsigned format,unsigned cpsm,unsigned seed,unsigned selector=0) {
    const unsigned width=32,height=16;
    const auto bytes=hip_textures::sample_bytes(width,height,format);
    const bool indexed=fixture_indexed(format),four=fixture_four(format);
    const auto pal_width=four ? 8u : 16u,pal_height=four ? 2u : 16u;
    const auto pal_bytes=indexed ? hip_textures::sample_bytes(pal_width,pal_height,cpsm) : 0;
    st64(at,tex0(format,width,height,cpsm));st64(at+8,std::uint64_t(selector)<<32);
    st32(at+16,bytes/4);st32(at+20,pal_bytes/4);st16(at+24,width);st16(at+26,height);
    st16(at+28,pal_width);st16(at+30,pal_height);pattern(at+32,bytes,seed);pattern(at+32+bytes,pal_bytes,seed+43);
    return at+32+bytes+pal_bytes;
}
void setup_embedded(unsigned format,unsigned cpsm,bool repeat=false,bool once=false) {
    std::memset(PS2_RAM+object,0,0x100000);runtime_reset();
    proof::plain_chunk=records;proof::packet_chunk=packets;proof::attachment_chunk=0;
    st32(records+12,repeat ? 2 : 1);st32(packets+12,1);
    auto next=embedded(records+16,format,cpsm,11);
    if (repeat) embedded(next,format,cpsm,157,1);
    material_record(packets+16,tex0(format,32,16,cpsm));
    if (once) {st32(object+28,configuration);st32(configuration,1);}
    pristine.assign(PS2_RAM,PS2_RAM+kRamSize);
}
unsigned make_picture(unsigned at,unsigned type,unsigned clut,unsigned levels,unsigned width,unsigned height,unsigned seed) {
    constexpr unsigned formats[]{2,1,0,20,19};const auto format=formats[type-1];
    const unsigned header=levels>1 ? 96 : 48,colors=clut ? (type==4 ? 16 : 256) : 0;
    const auto cpsm=(clut&63)==1 ? 2u : (clut&63)==2 ? 1u : 0u;
    unsigned image_size{},w=width,h=height;
    for (unsigned i=0;i<levels;++i) {
        const auto bytes=hip_textures::sample_bytes(w,h,format);
        if (i+1<levels) st32(at+64+4*i,bytes);
        pattern(at+header+image_size,bytes,seed+i*17);image_size+=bytes;w/=2;h/=2;
    }
    const auto palette_size=colors ? hip_textures::sample_bytes(colors,1,cpsm) : 0;
    st32(at,header+image_size+palette_size);st32(at+4,palette_size);st32(at+8,image_size);
    st16(at+12,header);st16(at+14,colors);st8(at+17,levels);st8(at+18,clut);st8(at+19,type);
    st16(at+20,width);st16(at+22,height);st64(at+24,tex0(format,width,height,cpsm));
    pattern(at+header+image_size,palette_size,seed+79);return at+header+image_size+palette_size;
}
void setup_tim2(unsigned type,unsigned clut,unsigned levels=1,bool once=false) {
    std::memset(PS2_RAM+object,0,0x100000);runtime_reset();
    proof::plain_chunk=0;proof::packet_chunk=packets;proof::attachment_chunk=records;
    st32(records+12,1);st32(records+16,0);st32(records+20,file);st32(packets+12,1);
    material_record(packets+16,0xa000000000000000ull|tex0(0,8,8,0));
    st32(file,0x324d4954);st8(file+4,4);st8(file+5,0);st16(file+6,2);
    const auto second=make_picture(file+16,type,clut,levels,32,32,37);
    make_picture(second,type,clut,levels,32,32,103);
    if (once) {st32(object+28,configuration);st32(configuration,1);}
    pristine.assign(PS2_RAM,PS2_RAM+kRamSize);
}
void compare_palette(const std::vector<proof::Blit> &blits,std::size_t first,const proof::Image &native,unsigned format) {
    const auto stride=at1_tim2_transfer::transfer_bits(native.format)/8;
    check(native.height==1 && stride,"native palette was not normalized to logical colors");
    for (unsigned k=0;k<native.width;++k) {
        const auto j=(k&~0x18u)|((k&8u)<<1)|((k&16u)>>1);
        const bool four=fixture_four(format);
        const auto x=four ? k&7u : j&15u,y=four ? k>>3 : j>>4;
        const proof::Blit *writer=nullptr;
        for (std::size_t i=first;i<blits.size();++i) {
            const auto &b=blits[i];
            if (x>=b.x && y>=b.y && x-b.x<b.width && y-b.y<b.height) writer=&b;
        }
        check(writer && writer->format==native.format,"native palette has no corresponding source color writer");
        const auto offset=((y-writer->y)*writer->width+x-writer->x)*stride;
        check(!std::memcmp(native.pixels.data()+k*stride,writer->pixels.data()+offset,stride),"native palette color differs from original source layout");
    }
}
void compare_one(bool tim2,unsigned levels) {
    callback(false,tim2,1);const auto original_handle=ld32(object+24);
    check(original_handle && !ld32(object+28),"original callback did not publish its plugin state");
    callback(false,tim2,3);
    const auto original=proof::oracle_flush();
    const auto expected_tex0=ld64(packets+32),expected_tex1=ld64(packets+48);
    restore_pristine();callback(true,tim2,1);
    check(ld32(object+24)==original_handle && !ld32(object+28),"native callback changed caller-visible plugin state");
    callback(true,tim2,2);callback(true,tim2,3);
    check(proof::published.empty(),"source payload was read before the original flush frontier");
    native_flush();check(proof::sdk_graphics==0,"native texture author still executes a graphics SDK list");
    check(proof::published.size()>=levels && original.size()>=levels,"native source omitted an image level");
    for (unsigned i=0;i<levels;++i) {
        const auto &actual=proof::published[i];const auto &expected=original[i];
        check(!actual.id.part && actual.width==expected.width && actual.height==expected.height && actual.format==expected.format &&
              actual.pixels==expected.pixels,"native image differs from the original source REF transfer");
    }
    const auto material=hip_scene::material(packets+16);
    check(material && material->image_source==proof::published[0].id,"HiP material is not bound to its native image owner");
    for (unsigned i=1;i<levels;++i)check(material->mip_sources[i-1]==proof::published[i].id,"HiP material lost a native mip source");
    constexpr auto address_bits=0xfffffull|(0x3fffull<<37)|(7ull<<61);
    const auto &sampler=material->values.contexts[0];
    check(sampler.texture_value==(expected_tex0&~address_bits),"native source sampler changed");
    check(sampler.filter_value==expected_tex1,"native source mip filtering changed");
    if (proof::published.size()>levels) {
        check(material->palette_source.image==proof::published[levels].id,"HiP material lost its independent palette owner");
        // The guest CLUT holds 32 banks of 16-bit colors or 16 banks of
        // 32-bit colors. The owned source still starts at logical index zero.
        const auto storage=unsigned(expected_tex0>>51)&15u;
        const auto banks=storage==2 || storage==10 ? 32u : 16u;
        const auto first=unsigned(expected_tex0>>56)%banks*16u;
        check(material->palette_source.first==first,"HiP palette selection changed the original CSA bank semantics");
        check(material->palette_source.count==proof::published[levels].width,"HiP palette extent differs from its upload");
        if (!tim2) check(proof::published[levels].width==(fixture_four(proof::published[0].format) ? 16u : 256u),
                         "embedded HiP lost source colors at a destination bank boundary");
        compare_palette(original,levels,proof::published[levels],proof::published[0].format);
    }
    constexpr auto child=packets+512;
    st64(child,(1ull<<60)|1);st64(child+8,14);st64(child+16,0x44);st64(child+24,0x42);
    const auto inherited=hip_scene::material(child,material);
    check(inherited && inherited->image_source==material->image_source &&
          inherited->palette_source==material->palette_source && inherited->mip_sources==material->mip_sources,
          "HiP child material discarded its inherited native image, palette or mip levels");
    st64(child+16,tex0(0,8,8));st64(child+24,6);
    const auto replaced=hip_scene::material(child,material);
    check(replaced && !replaced->image_source && !replaced->palette_source &&
          std::all_of(replaced->mip_sources.begin(),replaced->mip_sources.end(),[](auto id){return !id;}),
          "HiP child texture override retained the preceding native image levels");
    const auto held=material->image_source;
    callback(true,tim2,4);check(!ld32(object+24) && !ld32(object+28),"native callback did not retire plugin state");
    native_flush();check(!proof::retired.empty() && material->image_source==held,"retirement mutated a retained native material");
}
void section_material_case() {
    setup_embedded(19,2,true);
    constexpr unsigned shape=object+0x100,plain_shape=object+0x180,section=object+0x200;
    constexpr unsigned test_coverage=1u|(6u<<1)|(64u<<4)|(1u<<16)|(2u<<17);
    constexpr unsigned deeper_coverage=(test_coverage&~0xff0u)|(96u<<4);
    st32(shape+4,records);st32(shape+8,packets);st32(plain_shape+4,records);
    st32(section+12,1);
    st64(section+32,(1ull<<60)|1);st64(section+40,14);
    st64(section+48,test_coverage);st64(section+56,0x47);

    hip_scene::Part part;
    part.sections.push_back({section});
    const auto selected=[&](unsigned state) {
        return hip_scene::part_materials(part,state).get(0,section);
    };
    const auto before_attachment=selected(shape);

    callback(true,false,1);
    callback(true,false,3);
    native_flush();
    check(proof::published.size()==4,"indexed source fixture needs two images and their palettes");
    const auto packet=selected(shape),plain=selected(plain_shape);
    check(packet->image_source==proof::published[2].id && packet->palette_source.image==proof::published[3].id,
          "HiP packet material did not attach the selected image and palette");
    check(plain->image_source==proof::published[0].id && plain->palette_source.image==proof::published[1].id,
          "a different Shape did not retain its plain source image and palette");
    check(packet->values.contexts[0].test_value==test_coverage &&
          !(plain->values.contexts[0].fields&scene_source::WorldMaterialContext::test),
          "plain and packet Shapes incorrectly shared a coverage author");

    st32(shape+16,31); // matrix/animation state outside the material selectors
    check(selected(shape)==packet && selected(plain_shape)==plain,
          "unrelated Shape state republished its resident material");
    st64(section+48,deeper_coverage);
    const auto revised=selected(shape);
    check(before_attachment && !before_attachment->image_source &&
          before_attachment->values.contexts[0].test_value==test_coverage,
          "first read after source edits and texture attachment lost the original material");

    check(revised->values.contexts[0].test_value==deeper_coverage &&
          packet->values.contexts[0].test_value==test_coverage &&
          revised->image_source==packet->image_source && selected(plain_shape)==plain,
          "a coverage edit updated another Shape or rewrote a retained material");

    st32(shape+8,0);
    check(selected(shape)==plain,"changing the Shape texture table did not select the plain material");
    st32(section+8,1);
    const auto plain_second=selected(shape);
    check(plain_second->image_source==packet->image_source &&
          selected(plain_shape)==plain_second,"shared authored selector did not pick the second image");
    st32(section+12,0);
    check(!selected(shape) && !selected(plain_shape),"disabled section retained visible material state");
    st32(section+12,1);
    check(selected(shape)==plain_second,"reenabled section lost its material");

    // The total index extent can stay the same while one source record grows
    // and its successor moves. Later writes must watch the new header.
    constexpr auto table=object+0x800;
    const auto write_blend=[](unsigned at,unsigned loops,unsigned equation) {
        st64(at,(1ull<<60)|loops);st64(at+8,14);
        st64(at+16,equation);st64(at+24,0x42);
        if (loops==2) { st64(at+32,0);st64(at+40,0xf); }
    };
    write_blend(table+16,1,0x44);write_blend(table+48,2,0x48);
    bool observed_skipped=false;
    publish_ram_probe(table+32,8,[&](std::uint8_t *out) {
        observed_skipped=true;
        const std::uint64_t value=0x44;
        std::memcpy(out,&value,sizeof(value));
    });
    st32(shape+8,table);
    check(selected(shape)->values.contexts[0].blend_value==0x48,"HiP skipped the second source packet");
    check(!observed_skipped && ld64(table+32)==0x44 && observed_skipped,
          "selecting a later material observed an unrelated skipped packet payload");
    write_blend(table+16,2,0x44);write_blend(table+64,1,0x42);
    check(selected(shape)->values.contexts[0].blend_value==0x42,"HiP reused an old index with the same extent");
    st64(table+64+16,0x54);
    check(selected(shape)->values.contexts[0].blend_value==0x54,"HiP did not observe the selected packet's new range");
    st32(shape+8,0);
    check(selected(shape)==plain_second,"HiP did not restore the authored plain selection");

    callback(true,false,4);
    native_flush();
    const auto released=selected(shape);
    check(released && !released->image_source && plain_second->image_source==packet->image_source,
          "texture retirement failed to revoke the source binding while preserving held frames");
}

void embedded_case() {
    for (const auto format:{0u,1u,2u,10u,19u,20u,27u,36u,44u}) {
        for (const auto palette:{0u,1u,2u,10u}) {
            if (!fixture_indexed(format) && palette) continue;
            setup_embedded(format,palette);compare_one(false,1);
        }
    }
    setup_embedded(0,0,true);callback(false,false,1);callback(false,false,3);
    const auto original=proof::oracle_flush();check(original.size()==2,"source embedded continuation fixture is incomplete");
    restore_pristine();callback(true,false,1);callback(true,false,3);native_flush();
    const auto material=hip_scene::material(packets+16);
    check(material->image_source==proof::published[1].id && !material->mip_sources[0],"nonzero embedded selector was incorrectly converted to a mip");
    check(proof::published[1].pixels==original[1].pixels,"embedded continuation changed its source image");
    const auto direct=hip_scene::texture_material(records+16);
    check(direct->image_source==proof::published[0].id,"plain source record requires a rewritten A+D descriptor");
    for (const auto format:{19u,20u}) for (const auto storage:{0u,2u,10u}) {
        setup_embedded(format,storage);
        st64(records+16,ld64(records+16)|(19ull<<56));st64(packets+32,ld64(packets+32)|(19ull<<56));
        pristine.assign(PS2_RAM,PS2_RAM+kRamSize);compare_one(false,1);
    }
}
void tim2_case() {
    for (const auto type:{1u,2u,3u}) {setup_tim2(type,0,3);compare_one(true,3);}
    for (const auto type:{4u,5u}) for (const auto clut:{1u,2u,3u,0x81u,0x82u,0x83u}) {
        setup_tim2(type,clut,3);compare_one(true,3);
    }
    // The alternate whole-row T4 family needs two complete rows; its CLUT
    // can contain more than the sixteen selected entries.
    for (const auto clut:{0x41u,0x42u,0x43u}) {
        setup_tim2(4,clut);const auto pic=file+16,old=ld32(pic+4);
        st16(pic+14,32);st32(pic+4,old*2);st32(pic,ld32(pic)+old);
        pattern(pic+ld16(pic+12)+ld32(pic+8),old*2,93);pristine.assign(PS2_RAM,PS2_RAM+kRamSize);
        compare_one(true,1);
    }
}
void ordering_case() {
    setup_tim2(5,3);
    callback(false,true,1);callback(false,true,3);
    const auto pixels=file+16+48;st8(pixels,0xc3);st8(pixels+17,0x4a);
    const auto expected=proof::oracle_flush();
    restore_pristine();callback(true,true,1);callback(true,true,3);st8(pixels,0xc3);st8(pixels+17,0x4a);native_flush();
    check(proof::published[0].pixels==expected[0].pixels,"native REF payload was captured too early");
    const auto first=proof::published[0].id;
    st8(pixels,0x15);callback(true,true,3);native_flush();
    check(proof::published.size()==3 && proof::published[2].id==first &&
          proof::published[2].pixels!=proof::published[0].pixels,
          "image edit lost its new pixels or unnecessarily republished its unchanged palette");
    const auto prior_picture=proof::published.size();
    Cpu c{};set32(c.r[4],object);set32(c.r[5],0);set32(c.r[6],1);set32(c.r[31],0x100088);
    extracted::native_unit_008E(c,0x33b360);callback(true,true,3);native_flush();
    check(proof::published.size()>prior_picture && proof::published[prior_picture].id==first &&
          proof::published[prior_picture].pixels[0]==103,"TIM2 picture update lost its owned lifetime or new payload");
    const auto selected_picture=proof::published.size();
    set32(c.r[4],object);set32(c.r[5],0);set32(c.r[6],1);set32(c.r[31],0x100088);
    extracted::native_unit_008E(c,0x33b360);callback(true,true,3);native_flush();
    check(proof::published.size()==selected_picture,"reselecting the same picture republished unchanged samples");
    for(bool tim2:{false,true}) {
        if(tim2)setup_tim2(3,0,1,true);else setup_embedded(0,0,false,true);
        // The removed pool config and plugin list/placement slots are now
        // unrelated memory. Neither initialization nor a draw may dereference
        // them, even if they point outside RAM.
        st32(object+28,0xdeadbeef);callback(true,tim2,1);
        const auto handle=ld32(object+24),pixel=tim2?file+16+48:records+48;
        for(unsigned offset=0;offset<(tim2?20u:16u);offset+=4)st32(handle+offset,0xdeadbeef);
        callback(true,tim2,3);callback(true,tim2,3);native_flush();
        check(proof::published.size()==1,"repeated source callbacks duplicated an unchanged image");
        callback(true,tim2,3);native_flush();
        check(proof::published.size()==1,"clean source pixels were copied and published again");
        // A store to the adjacent source header shares the first image page
        // but is outside its actual samples. The author has already captured
        // that header's layout; callback/flush reads only the image value.
        st8(pixel-1,ld8(pixel-1)^0x80);callback(true,tim2,3);native_flush();
        check(proof::published.size()==1,"same-page source-header write republished an unchanged image");
        st8(pixel,ld8(pixel));callback(true,tim2,3);native_flush();
        check(proof::published.size()==1,"same-value image write acquired a redundant publication");
        callback(true,tim2,3);st8(pixel,0xc3);native_flush();
        check(proof::published.size()==2 && proof::published.back().pixels[0]==0xc3,
              "a write between source callback and flush was lost");
        const std::uint8_t changed=0x6a;copy_to_ram(pixel+17,&changed,1);
        callback(true,tim2,3);native_flush();
        check(proof::published.size()==3 && proof::published.back().pixels[17]==changed,
              "native RAM publication did not invalidate source image readiness");
        st32(0x1a00000,13);callback(true,tim2,3);native_flush();
        check(proof::published.size()==3,"unrelated RAM write invalidated an owned image");
        Cpu manager{};at1_texture_manager::retire(manager,0);
        callback(true,tim2,3);native_flush();
        check(proof::published.size()==3,"texture-manager reset revoked an independent HiP image");
        at1_tim2_transfer::reset_publications();callback(true,tim2,3);native_flush();
        check(proof::published.size()==4,"GPU replacement retained a stale source publication");
        source_memory_revision::replace_ram(PS2_RAM);callback(true,tim2,3);native_flush();
        check(proof::published.size()==5,"RAM replacement retained a stale source publication");
        check(ld32(object+28)==0xdeadbeef,"native owner rewrote removed pool config");
        callback(true,tim2,4);native_flush();
        check(!at1_tim2_transfer::published({proof::published.front().id.object,0,0}),
              "retired native HiP image retained readiness");
    }
    // Only the low nibble of an odd T4 extent is observable. The source
    // boundary must canonicalize it before comparing published contents.
    const auto odd=hip_textures::image(records+48,3,1,20,16,hip_textures::identity());
    st8(records+48,0x21);st8(records+49,0x43);
    const auto canonical=hip_textures::capture(odd);
    st8(records+49,0xb3);
    check(canonical.pixels==std::vector<std::uint8_t>{0x21,0x03} &&
          hip_textures::capture(odd).pixels==canonical.pixels,
          "unused T4 nibble changed canonical source samples");
}
void submission_case() {
    // Execute the production Shape handoff with real pending source images.
    // Poison the retired queue cursor: it has no authority over native work.
    setup_tim2(3,0);callback(true,true,1);callback(true,true,3);
    constexpr unsigned state=0x1b00000,hierarchy=state+128,common=state+1024;
    constexpr scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    std::memset(PS2_RAM+state,0,2048);st32(state+12,hierarchy);
    std::memcpy(PS2_RAM+common,&identity,64);std::memcpy(PS2_RAM+common+64,&identity,64);
    hip_scene::binding_epoch();hip_scene::binding.common=common;hip_scene::binding.program=hip_scene::programs[0];
    st32(0xa83740,0xdeadbeef);
    Cpu c{};c.budget=1000000;set32(c.r[4],state);set32(c.r[29],0x1e00000);set32(c.r[31],0x100088);
    for(unsigned reg=16;reg<=20;++reg)c.r[reg].d[0]=0x132400000ull+reg;
    const auto before=c;
    // A selected record reaches the submission boundary even when its consumer
    // is missing. The texture owner must already have published the image.
    st32(hierarchy+12,1);st32(hierarchy+16+12,0);
    st32(state+52,state+512);st32(state+512,~0u);
    at1_geometry::world_batch_submit.store(nullptr);
    bool reached_draw=false;
    try {hip_scene::submission(c);} catch(const std::runtime_error &error) {
        reached_draw=std::string(error.what())=="HiP persistent scene consumer is unavailable";
    }
    check(reached_draw && proof::published.size()==1,
          "native image publication did not precede the Shape draw boundary");
    callback(true,true,3);c=before;
    constexpr unsigned unrelated=0x1b01000;
    bool completed=false;
    publish_ram_probe(unrelated,1,[&](std::uint8_t *out) { *out=0x9a;completed=true; });
    st32(hierarchy+16+8,1); // a culled Shape returns with the same missing consumer
    hip_scene::submission(c);
    check(proof::published.size()==1 && c.pc==before.r[31].w[0] && c.r[29].d[0]==before.r[29].d[0],
          "native Shape handoff republished unchanged images or lost its return ABI");
    check(!completed,"Shape handoff waited for an unrelated capture");
    check(ld8(unrelated)==0x9a && completed,"Shape handoff lost the unrelated capture");
    for(unsigned reg=16;reg<=20;++reg)check(c.r[reg].d[0]==before.r[reg].d[0],"Shape handoff changed a saved register");
    check(ld32(0xa83740)==0xdeadbeef && proof::sdk_graphics==0,"Shape handoff retained a graphics queue dependency");
}
void lifetime_case() {
    setup_embedded(0,0);callback(true,false,1);callback(true,false,3);native_flush();
    const auto old=hip_scene::material(packets+16);
    const auto old_id=old->image_source.object;
    callback(true,false,4);native_flush();
    proof::heap=0x1200000;callback(true,false,1);callback(true,false,3);native_flush();
    const auto current=hip_scene::material(packets+16);
    check(current!=old && current->image_source.object!=old_id && old->image_source.object==old_id,"reused source allocation resurrected an old image owner");
    check(std::find(proof::retired.begin(),proof::retired.end(),old_id)!=proof::retired.end(),"retired image owner was not released");
    setup_embedded(0,0);callback(true,false,1);callback(true,false,3);
    const auto queued=hip_scene::material(packets+16)->image_source;
    st8(records+48,0x44);callback(true,false,4);
    state::Writer writer;hip_textures::source_state(writer);
    hip_textures::reset();state::Reader reader(writer.out.data(),writer.out.size());hip_textures::source_state(reader);
    st8(records+48,0xaa);proof::heap=0x1200000;callback(true,false,1);callback(true,false,3);native_flush();
    check(proof::published.size()==2 && proof::published[0].id==queued && proof::published[0].pixels[0]==0x44 &&
          proof::published[1].pixels[0]==0xaa && proof::published[1].id!=queued,
          "retire-before-flush read a reused source allocation or lost its saved pending value");
}
void restore_case() {
    // At destination 304 the 256-color source crosses slot 511. Preserve
    // the whole immutable upload and the destination separately in state.
    setup_embedded(19,2);
    st64(records+16,ld64(records+16)|(19ull<<56));st64(packets+32,ld64(packets+32)|(19ull<<56));
    callback(true,false,1);callback(true,false,3);
    {
        state::Writer saved;hip_textures::source_state(saved);
        hip_textures::reset();
        state::Reader restored(saved.out.data(),saved.out.size());hip_textures::source_state(restored);
        const auto material=hip_scene::material(packets+16);
        check(material && material->palette_source.first==304 && material->palette_source.count==256,
              "restore truncated the owned HiP palette at the guest CLUT boundary");
        native_flush();
        check(proof::published.size()==2 && proof::published[1].width==256,"restore lost pending palette colors");
    }
    setup_tim2(5,3,3);callback(true,true,1);callback(true,true,3);
    const auto old=hip_scene::material(packets+16);
    state::Writer writer;hip_textures::source_state(writer);
    const std::vector<std::uint8_t> ram(PS2_RAM,PS2_RAM+kRamSize);
    hip_textures::reset();st32(object+24,0);proof::heap=0x1200000;callback(true,true,1);
    const auto future=hip_scene::material(packets+16)->image_source.object;
    std::memcpy(PS2_RAM,ram.data(),ram.size());source_memory_revision::replace_ram(PS2_RAM);
    state::Reader reader(writer.out.data(),writer.out.size());hip_textures::source_state(reader);
    check(hip_scene::material(packets+16)->image_source==old->image_source,"restore lost native material identity");
    native_flush();check(proof::published.size()==4 && proof::published[0].id==old->image_source,"restore lost pending source uploads or mip order");
    callback(true,true,4);native_flush();proof::heap=0x1200000;callback(true,true,1);
    check(hip_scene::material(packets+16)->image_source.object>future,"restored source identity allocator reused a future lifetime");
}
void producers_case() {
    constexpr unsigned model=0x1198000,shape=0x1199000,other=0x119a000,gp=0x1d00000,stack=0x1f00000,returned=0x100088;
    for(bool initialize:{false,true})for(bool image:{false,true})for(unsigned pool:{0u,0xdeadbeefu})
    for(int configuration_mode:{-1,2}) {
        const auto seed=[&](bool native) {
            std::memset(PS2_RAM+model,0,0x3000);
            st32(model,shape);st32(model+4,other);st32(model+8,image?object:0);st32(model+76,shape+256);
            st32(model+32,0xc0ffee);st32(model+36,0xbadf00d);st32(model+44,unsigned(configuration_mode));
            st32(object+28,0xfeedface);st32(gp-28640,pool);proof::cpu_calls.clear();proof::callback_count=0;
            proof::native_mode=native;proof::suspend_callback=native?1:0;
            Cpu c{};set32(c.r[29],stack);set32(c.r[31],returned);set32(c.r[16],model);
            set32(c.r[4],model);set32(c.r[28],native?0x10000000:gp);c.budget=100000;
            return c;
        };
        auto reference=seed(false);
        extracted::oracle_unit_0013(reference,initialize?0x14f1b0:0x14f364);
        const auto expected=proof::cpu_calls;
        const auto expected_output=ld32(model+4),expected_shape_config=ld32(other+28);
        auto candidate=seed(true);
        extracted::native_unit_0013(candidate,initialize?0x14f1b0:0x14f364);
        check(candidate.pc==0xfeed0000u && proof::callback_count==1,"HiP producer skipped its real CPU callback");
        proof::suspend_callback=0;extracted::native_unit_0013(candidate,candidate.r[31].w[0]);
        check(candidate.pc==reference.pc && candidate.r[29].w[0]==stack && proof::cpu_calls==expected,
              "HiP config removal changed chunk lookup or plugin execution order");
        check(ld32(model+4)==expected_output && ld32(other+28)==expected_shape_config,
              "HiP config removal changed the unrelated Shape configuration");
        check(ld32(model+32)==0xc0ffee && ld32(model+36)==0xbadf00d && ld32(object+28)==0xfeedface,
              "HiP producer retained physical pool configuration writes");
    }
}
void continuations_case() {
    for(bool tim2:{false,true})for(unsigned suspend=1;suspend<=3;++suspend) {
        if(tim2)setup_tim2(3,0);else setup_embedded(0,0);
        callback(true,tim2,1,suspend);
        check(proof::allocations==1 && hip_textures::assets.size()==1,"resumed HiP init duplicated its CPU allocation");
        callback(true,tim2,3);native_flush();
        check(proof::published.size()==1 && proof::sdk_graphics==0,"resumed HiP init lost native ownership");
        callback(true,tim2,4,1);native_flush();
        check(proof::frees==1 && hip_textures::assets.empty() && proof::retired.size()==1,
              "resumed HiP release changed its CPU free or native retirement");
    }
}
template<class F> void rejects(F call) { bool rejected=false;try {call();} catch (const std::runtime_error &) {rejected=true;}check(rejected,"unowned source variant was silently admitted"); }
void guards_case() {
    setup_tim2(3,0);callback(true,true,1);
    // Cold authentication with unrelated RAM work, then a sparse palette
    // whose unselected middle color must not become an observation.
    constexpr unsigned palette=0x1b02000;
    hip_textures::Samples samples{{1,1,0},palette,3,1,0,12,{0,2},{},0,{}};
    st32(palette,0x04030201);st32(palette+8,0x08070605);
    bool completed=false;
    source_memory_revision::replace_ram(ram_identity());
    publish_ram_probe(palette+4,4,[&](std::uint8_t *out) {
        std::fill_n(out,4,0xa7);completed=true;
    });
    check(hip_textures::source_matches() && !completed,"HiP proof waited for unrelated pixels");
    const auto before=hip_textures::capture(samples);
    check(!completed && before.pixels==std::vector<std::uint8_t>{1,2,3,4,5,6,7,8},
          "unselected HiP palette color delayed selected samples");
    publish_ram_probe(palette+11,1,[](std::uint8_t *out) { *out=0xf0; });
    check(hip_textures::capture(samples).pixels==std::vector<std::uint8_t>{1,2,3,4,5,6,7,0xf0}
              && !completed,
          "HiP capture missed the selected byte or read the unrelated color");
    check(ld8(palette+4)==0xa7 && completed,"HiP capture discarded the deferred color");
    for (const auto at:{0x14f1b0u,0x14f380u,0x33a654u,0x336ed8u,0x32f710u,0xa634c0u,0x592cd8u}) {
        const auto original=ld8(at);st8(at,original^1);rejects([&]{callback(true,true,3);});st8(at,original);
        check(hip_textures::source_matches(),"restored source guard remained invalid");
    }
    callback(true,true,3);native_flush();check(proof::published.size()==1,"source guard recovery did not restore publication");
}
void invalid_case() {
    setup_tim2(3,0);st32(file+16+8,1);rejects([&]{callback(true,true,1);});
    check(hip_textures::assets.empty() && proof::published.empty(),"partial malformed source image was published");
    setup_embedded(0,0);st32(records+16+16,0xffffffffu);rejects([&]{callback(true,false,1);});
    check(hip_textures::assets.empty(),"overflowing source image acquired a lifetime");
    setup_tim2(3,0);st16(file+16+20,1);st16(file+16+22,1);rejects([&]{callback(true,true,1);});
    setup_tim2(4,0x43);callback(true,true,1);callback(true,true,3);native_flush();
    namespace images=ps2::renderer::gpu::hw::native_image;
    images::Registry owner;
    const auto &image=proof::published[0],&palette=proof::published[1];
    const auto pixels=owner.upload({image.id.object},{image.width,image.height,image.format},image.pixels);
    const auto colors=owner.upload({palette.id.object,1},{palette.width,palette.height,palette.format},palette.pixels);
    const auto selected=owner.load_palette(*colors,{{},0,palette.width,0,0,images::PaletteOrder::linear});
    check(selected && !images::decode(*pixels,selected.get(),0x8000000080ull,false,image.width,image.height,palette.format),
          "partial source palette invented colors absent from the source author");
}
}

int main(int argc,char **argv) {
    try {
        check(argc==3,"expected retail ELF and case");
        ee_fixture::load_retail_payload(argv[1],PS2_RAM);
        source_memory_revision::replace_ram(PS2_RAM);
        const std::string name=argv[2];
        if (name=="embedded") embedded_case();else if (name=="tim2") tim2_case();else if (name=="ordering") ordering_case();
        else if (name=="submission") submission_case();else if (name=="section-material") section_material_case();
        else if (name=="lifetime") lifetime_case();else if (name=="restore") restore_case();else if (name=="guards") guards_case();
        else if (name=="producers") producers_case();else if (name=="continuations") continuations_case();
        else if (name=="invalid") invalid_case();else throw std::runtime_error("unknown source fixture");
        std::cout<<"PASS "<<name<<'\n';return 0;
    } catch (const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
}
