#include "ps2/generated.hpp"
#include "at1_effect_source_trace.hpp"
#include "at1_effect_author.hpp"
#include "at1/effect_wave.hpp"
#include <cassert>
#include <cmath>
#include <fstream>
#include <vector>

namespace ps2 {
std::uint8_t g_ram[kRamSize], g_spr[kScratchpadSize];
bool g_watch_on = false;
std::uint32_t g_watch_base{}, g_watch_end{};
void watch_hit(std::uint32_t, std::uint32_t, const char*) { std::abort(); }
std::uint8_t slow_ld8(std::uint32_t) { std::abort(); }
std::uint16_t slow_ld16(std::uint32_t) { std::abort(); }
std::uint32_t slow_ld32(std::uint32_t) { std::abort(); }
std::uint64_t slow_ld64(std::uint32_t) { std::abort(); }
void slow_ld128(std::uint32_t, Reg128&) { std::abort(); }
void slow_st8(std::uint32_t, std::uint8_t) { std::abort(); }
void slow_st16(std::uint32_t, std::uint16_t) { std::abort(); }
void slow_st32(std::uint32_t, std::uint32_t) { std::abort(); }
void slow_st64(std::uint32_t, std::uint64_t) { std::abort(); }
void slow_st128(std::uint32_t, const Reg128&) { std::abort(); }
void breakpoint(Cpu&, std::uint32_t) { std::abort(); }
bool preempt(Cpu&) { std::abort(); }
void dispatch(Cpu&, unsigned, unsigned) { std::abort(); }
std::uint64_t frame_count() { return 101; }
}

namespace gen {
using namespace ps2;
constexpr unsigned queue=0x00ade9c0;
constexpr unsigned target=0x3800;
static bool typed;
void unit_0004(Cpu&, unsigned, unsigned);
void unit_001F(Cpu&, unsigned, unsigned);
void unit_001E(Cpu&, unsigned, unsigned);
void unit_0009(Cpu&, unsigned, unsigned);
void unit_0000(Cpu& c, unsigned entry, unsigned) {
    assert(typed && (entry==124 || entry==135));
    set32(c.r[2],target); // Same original allocation, different logical generations.
    c.pc=c.r[31].w[0];
}
void unit_0001(Cpu& c, unsigned entry, unsigned) {
    assert(typed && entry==259); // Do not submit DMA, leave RAM writer observable.
    st32(queue+48,0);
    c.pc=c.r[31].w[0];
}
void unit_0003(Cpu& c, unsigned, unsigned) { assert(typed); c.pc=c.r[31].w[0]; }
void unit_008F(Cpu& c, unsigned, unsigned) { assert(typed); c.pc=c.r[31].w[0]; }
void unit_0016(Cpu&, unsigned, unsigned);
void unit_0015(Cpu&, unsigned, unsigned);
static constexpr auto entries_001E=[] {
    std::array<unsigned,4096> entries{};
    entries[(0x179d5c-0x178000)/4]=229;
    return entries;
}();
void unit_00B2(Cpu& c, unsigned entry, unsigned) {
    assert(entry==287 || entry==278); // The separate retail libm is a test boundary.
    auto x=std::bit_cast<float>(c.f[12]);
    c.f[0]=std::bit_cast<std::uint32_t>(entry==287 ? std::sin(x) : std::cos(x));
    c.pc=c.r[31].w[0];
}
#include "effect_source_slices.inc"
}

static void typed_test() {
    using namespace ps2;
    namespace author=ps2::at1_effect_author;
    namespace model=at1::effect_author;
    constexpr unsigned owner=0x18000, actor=0x13000, gp=0x40000, sp=0x1000000;
    constexpr unsigned table=0x14000, start=0x15000, parts=0x16000, arrays=0x17000, buffer=0x20000;
    constexpr unsigned w=16,h=8;
    std::memcpy(g_ram+start,"HSE",3);
    st8(start+3,1); st8(start+4,1); st16(start+8,1);
    st16(start+14,5); st16(start+18,3); st8(start+24,1);
    st16(start+40,8); st16(start+42,8); st16(start+52,4096); st16(start+54,4096);
    st8(table,1); st32(table+4,start+12); st32(table+12,table+32); st32(table+16,parts);
    st8(table+32,1); // retail can relocate counts and keep the original parts
    st32(parts,start+28); st32(actor+8,table); st16(actor+52,11);
    st32(actor+16,5000); st32(actor+116,0x4000ff00); st8(actor+131,3);
    st32(actor+140,0x3f800000); st32(actor+144,0x3f800000);
    st16(gp-26614,w); st16(gp-26612,h); st8(gp-26615,2);
    gen::typed=true;
    struct Consumer {
        std::shared_ptr<const at1::hse_source::IndexedImage> source;
        std::vector<model::Group> groups;
        unsigned resolves{};
    } consumer;
    auto source=std::make_shared<at1::hse_source::IndexedImage>();
    source->indices.resize(65536,3); source->palette[3]=0x801f;
    consumer.source=std::move(source);
    auto image=[](void *context,std::uint16_t ordinal) noexcept {
        auto &s=*static_cast<Consumer*>(context);
        assert(ordinal==11); ++s.resolves;
        return s.source;
    };
    auto publish=[](void *context,model::Group &&group) noexcept {
        static_cast<Consumer*>(context)->groups.push_back(std::move(group));
    };
    // Reuse one allocation within mode 17 and across mode 5. The typed groups
    // must keep generations distinct and must not alter the original writes.
    auto run=[&](unsigned mode) {
        Cpu c{};
        c.budget=1000000;
        st32(gen::queue,buffer); st32(gen::queue+48,0);
        st32(owner+20,mode); st32(actor+148,mode==17 ? 32 : 0);
        st8(gp-26615,mode==17 ? 1 : 2);
        constexpr float project[16]={1,0,0,0, 0,1,0,0, 0,0,1,0, 2048,2048,0,1};
        std::memcpy(c.vu0.vf+20,project,sizeof(project));
        c.vu0.vf[0].w[3]=std::bit_cast<std::uint32_t>(1.f);
        st32(0xd01850,gen::queue);
        set32(c.r[16],owner); set32(c.r[29],sp); set32(c.r[28],gp);
        author::branch_begin(c,mode);
        for (unsigned i=0;i<2;++i) {
            set32(c.r[4],actor); set32(c.r[5],1); set32(c.r[6],arrays); set32(c.r[7],0);
            set32(c.r[8],arrays+4); set32(c.r[9],arrays+8); set32(c.r[10],arrays+12);
            const auto ra=mode==17 ? (i ? 0x17ea60 : 0x17e7ac) : (i ? 0x17f030 : 0x17ec84);
            set32(c.r[31],ra);
            if (mode==17 && i) c.vu0.vf[23].w[0]=std::bit_cast<std::uint32_t>(1000.f);
            st32(arrays,mode==17 ? 3 : 2); st32(arrays+4,i*9); st32(arrays+8,5); st32(arrays+12,4);
            gen::unit_001E(c,315,0);
            assert(c.pc==ra && c.r[29].w[0]==sp);
            if (mode==17 && i==0) {
                set32(c.r[4],actor); set32(c.r[5],3); set32(c.r[6],0);
                set32(c.r[7],7); set32(c.r[8],5); set32(c.r[9],4); set32(c.r[31],0x17e8b4);
                gen::unit_001E(c,210,0);
                assert(c.pc==0x17e8b4 && c.r[29].w[0]==sp);
            }
        }
        author::branch_end(c,mode==17 ? 0x17f24c : 0x17f1a8);
        return std::vector<std::uint8_t>(g_ram+buffer,g_ram+ld32(gen::queue));
    };
    const auto horizontal=run(17), vertical=run(5);
    assert(consumer.groups.empty() && !consumer.resolves);
    {
        author::ScopedCapture scope({&consumer,image,publish});
        assert(run(17)==horizontal && run(5)==vertical);
        assert(consumer.resolves==2 && consumer.groups.size()==2);
        st8(table+32,0);
        assert(!author::detail::pose(actor)); // a changed table cannot reuse asset geometry
        st8(table+32,1);
        consumer.source.reset();
        assert(run(5)==vertical && consumer.groups.size()==2); // No partial publication.
    }
    std::memset(g_ram+start,0,56);
    for (unsigned axis=0;axis<2;++axis) {
        const auto &group=consumer.groups[axis];
        const auto &original=axis ? vertical : horizontal;
        unsigned cursor=0;
        const auto word=[&]<class T>(unsigned at) {
            T value{};
            assert(at+sizeof(T)<=original.size());
            std::memcpy(&value,original.data()+at,sizeof(T));
            return value;
        };
        const unsigned generations=axis ? 2 : 3;
        assert(group.surfaces.size()==generations+1 && group.images.size()==1 && group.passes.size()==generations*3);
        const auto &image=std::get<model::Image::Indexed>(group.images[0].pixels);
        assert(image->indices.front()==3 && image->palette[3]==0x801f);
        assert(group.surfaces[1].clip.x16==(2048-w/2)*16 && group.surfaces[1].clip.width==w);
        for (unsigned i=0;i<generations;++i) {
            assert(std::get<model::Clear>(group.passes[i*3]).target==i+1);
            auto &paint=std::get<model::HseDraw>(group.passes[i*3+1]);
            assert(paint.target==i+1 && paint.pose->parts.size()==1 && paint.pose->parts[0].image==11);
            assert(paint.pose->duration==5 && paint.pose->x==3 && paint.material==model::Material{});
            auto &draw=std::get<model::SurfaceDraw>(group.passes[i*3+2]);
            assert(draw.source==i+1 && draw.target==0 && draw.material.tint[3]==0.5f);
            assert(draw.wave && draw.wave->phase_degrees==(axis ? int(i*9) : i==1 ? 7 : i==2 ? 9 : 0));
            assert(draw.wave->half_period==5 && draw.wave->projected==!axis);
            assert(draw.sprites.size()==(axis ? w : h*2));
            assert(draw.sprites[0].vertices[0].u16==8 && draw.sprites[0].vertices[0].v16==8);
            for (const auto &sprite:draw.sprites) {
                assert(sprite.culled==(!axis && i==2));
                if (sprite.culled) continue;
                while (cursor+112<=original.size() && (word.operator()<std::uint64_t>(cursor+32)&0x3fffu)!=gen::target)
                    cursor+=16;
                assert(cursor+112<=original.size());
                for (unsigned j=0;j<2;++j) {
                    const auto &v=sprite.vertices[j];
                    const auto at=cursor+j*32;
                    assert(word.operator()<std::int32_t>(at+48)==v.u16 && word.operator()<std::int32_t>(at+52)==v.v16);
                    assert(word.operator()<std::int32_t>(at+64)==v.x16 && word.operator()<std::int32_t>(at+68)==v.y16);
                    assert(word.operator()<std::int32_t>(at+72)==v.z);
                }
                cursor+=112;
            }
        }
    }
}

int main(int argc, char** argv) {
    using namespace ps2;
    constexpr unsigned start=0x100000, file_start=0x1000;
    constexpr unsigned queue=0x10000, buffer=0x11000, entry=0x13000, gp=0x40000, sp=0x1000000;
    constexpr unsigned width=16, height=8;
    constexpr std::uint64_t texture=0x2000000620213800ull;
    assert(argc==2 || argc==3);
    std::ifstream elf(argv[1],std::ios::binary);
    elf.seekg(file_start);
    assert(elf.read(reinterpret_cast<char*>(g_ram+start),9938616));
    if (argc==3) { typed_test(); return 0; }
    st16(gp-26614,width);
    st16(gp-26612,height);
    st8(gp-26615,2);
    st32(entry+16,5000);
    st32(entry+116,0x4000ff00);
    st32(entry+140,0x3f800000);
    st32(entry+144,0x3f800000);
    for (unsigned axis=0; axis<2; ++axis) {
        Cpu c{};
        c.budget=100000;
        set32(c.r[4],entry);
        set32(c.r[5],1);
        set32(c.r[29],sp+128);
        at1_effect_source_trace::wrapper(c);
        assert(c.r[29].w[0]==sp+128);
        set32(c.r[4],queue);
        set32(c.r[5],entry);
        c.r[6].d[0]=texture;
        set32(c.r[7],0);
        set32(c.r[8],5);
        set32(c.r[9],4);
        set32(c.r[28],gp);
        set32(c.r[29],sp);
        set32(c.r[31],axis ? 0x17b0c0 : 0x17b07c);
        st32(queue,buffer);
        st32(queue+48,0);
        gen::unit_001E(c,axis ? 374 : 365,0);
        const unsigned count=axis ? height : width;
        assert(c.pc==(axis ? 0x17b0c0 : 0x17b07c) && c.r[29].w[0]==sp);
        assert(ld32(queue+48)==count*7 && ld32(queue)==buffer+count*112);
        namespace shape = at1::effect_wave;
        const shape::Surface plane{width,height,count,0,0,width,height};
        const shape::Wave wave{axis ? shape::Axis::horizontal_bands : shape::Axis::vertical_bands,0,5,4};
        std::vector<shape::Strip> geometry(count);
        assert(shape::compose(plane,wave,geometry));
        const auto unchanged = geometry[0];
        auto bad = wave; bad.half_period = 0;
        assert(!shape::compose(plane,bad,geometry) && geometry[0].x0 == unchanged.x0);
        for (unsigned i=0; i<count; ++i) {
            const auto row=buffer+i*112;
            assert(ld64(row+32)==texture);
            const auto u0=ld32(row+48),v0=ld32(row+52),u1=ld32(row+80),v1=ld32(row+84);
            const auto x0=ld32(row+64),y0=ld32(row+68),x1=ld32(row+96),y1=ld32(row+100);
            assert(u0==(axis ? 8 : i*16+8) && v0==(axis ? i*16+8 : 8));
            assert(u1-u0==(axis ? width*16 : 16) && v1-v0==(axis ? 16 : height*16));
            assert(x1-x0==(axis ? width*16 : 16) && y1-y0==(axis ? 16 : height*16));
            if (i) assert(axis ? y0-ld32(row-112+68)==16 : x0-ld32(row-112+64)==16);
            const auto &mesh = geometry[i];
            // Authored geometry/texture order is the same. Native motion is
            // continuous rather than truncating to whole PS2 pixel positions.
            const auto ref_x=float(x0)/16-1728, ref_y=float(y0)/16-1824;
            if (std::abs(mesh.x0-ref_x) >= 1.01f || std::abs(mesh.y0-ref_y) >= 1.01f) {
                std::fprintf(stderr,"axis=%u band=%u native=%f,%f original=%f,%f\n",axis,i,mesh.x0,mesh.y0,ref_x,ref_y);
                std::abort();
            }
            assert(mesh.u0 == (float(u0)-8)/16/width && mesh.v0 == (float(v0)-8)/16/height);
            assert(mesh.u1 == (float(u1)-8)/16/width && mesh.v1 == (float(v1)-8)/16/height);
            if (i<3) std::printf("axis=%u ordinal=%u xy=%u,%u,%u,%u z=%08x,%08x uv=%u,%u,%u,%u\n",
                axis,i,x0,y0,x1,y1,ld32(row+72),ld32(row+104),u0,v0,u1,v1);
        }
    }
}
