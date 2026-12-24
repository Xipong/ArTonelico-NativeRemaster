#include "../fixtures/ram_probe.hpp"
#include "at1_fastboot.hpp"
#include "at1_fmv_hooks.hpp"
#include "at1_movie_rectangle.hpp"
#include "at1_ui_texture_source.hpp"
#include "at1_ui_screen.hpp"
#include "at1_widescreen.hpp"
#include "ps2/generated.hpp"
#include "native_image_resources.hpp"
#include <array>
#include <cassert>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>

namespace ps2 {
alignas(16) std::uint8_t g_ram[kRamSize]{},g_spr[kScratchpadSize]{};

bool preempt(Cpu&){return false;}
bool take_native_movie_skip(){return false;}
std::uint64_t frame_count(){return 1;}
std::uint8_t *aliased(unsigned address) {
    assert((address>>28)==2 && (address&0xfffffff)<kRamSize);
    return PS2_RAM+(address&0xfffffff);
}
#define LOAD(N,T) T slow_ld##N(unsigned address){return load<T>(aliased(address));}
LOAD(8,std::uint8_t) LOAD(16,std::uint16_t) LOAD(32,std::uint32_t) LOAD(64,std::uint64_t)
#define STORE(N,T) void slow_st##N(unsigned address,T value){store<T>(aliased(address),value);}
STORE(8,std::uint8_t) STORE(16,std::uint16_t) STORE(32,std::uint32_t) STORE(64,std::uint64_t)
void slow_ld128(unsigned address,Reg128 &value){value=load<Reg128>(aliased(address));}
void slow_st128(unsigned address,const Reg128 &value){store(aliased(address),value);}
void bad_entry(Cpu&,unsigned){std::abort();}
void breakpoint(Cpu&,unsigned){std::abort();}
void dispatch(Cpu&,unsigned,unsigned){std::abort();}
void call(Cpu&,unsigned,unsigned){std::abort();}
}
using namespace ps2;
namespace movie=ps2::renderer::at1_fmv;
namespace resources=ps2::renderer::gpu::hw::native_image;
namespace {
constexpr unsigned gp=0xa7ea70,loop=0x1e10000,object=loop+208,decoded=0x1400000;
constexpr unsigned display=0xade9c0,chain=0x1600000,descriptor=movie::image_descriptor;
constexpr unsigned returned=0x14d5f8,paused=0x87654320;
bool native_execution,decorate,pause_enabled,restore_on_pause,lifecycle_execution;
unsigned heap_cursor, writer_calls;
bool unpublished_movie;
std::vector<std::array<unsigned,5>> lifecycle_events;
unsigned source_width,source_height,upload_height,source_record,bank,graphics_calls,pubs,flushes;
resources::Registry registry;
std::vector<std::shared_ptr<const resources::Image>> retained;
std::vector<std::vector<std::uint8_t>> rows;
using Packet=std::array<std::uint8_t,112>;
std::vector<Packet> packets;
std::vector<screen_source::Draw> draws;
std::vector<std::uint8_t> current;
std::vector<std::uint64_t> retirements;
void callee(Cpu&,unsigned,unsigned,unsigned);
#include "movie_source.inc"

bool publish(Cpu&,unsigned owner,const at1_tim2_transfer::Upload &value) {
    assert(owner==display && value.valid() && value.source.object==descriptor && !value.source.part);
    assert(value.width>=source_width && value.height==std::bit_ceil(upload_height));
    const auto image=registry.upload({value.source.object,0,0},{value.width,value.height,value.format},value.pixels);
    assert(image);retained.push_back(image);++pubs;
    // Defined native padding may never acquire unrelated previous storage.
    for(unsigned y=0;y<value.height;++y)for(unsigned x=0;x<value.width;++x) {
        std::uint32_t actual,edge;
        std::memcpy(&actual,value.pixels.data()+(y*value.width+x)*4,4);
        std::memcpy(&edge,value.pixels.data()+(std::min(y,upload_height-1)*value.width+
                    std::min(x,source_width-1))*4,4);
        assert(actual==edge);
    }
    return true;
}
bool publish_owned(Cpu &cpu,unsigned owner,movie::native::CompactPixels &&payload) {
    assert(payload.valid());
    movie::native::expand_compact_pixels(payload.words,payload.width,payload.height,
                                        payload.layout.width,payload.layout.height);
    payload.layout.pixels={reinterpret_cast<const std::uint8_t *>(payload.words.data()),
                           payload.words.size()*sizeof(std::uint32_t)};
    return ::publish(cpu,owner,payload.layout);
}
void retire(Cpu&,std::uint64_t id) {assert(id==descriptor);registry.release_object(id);retirements.push_back(id);}
bool draw(Cpu &cpu,const screen_source::Draw &value) {
    assert(native_execution && value.texture.image.object==descriptor && !value.texture.palette);
    assert(ld32(display)==kScratchpadBase && !ld32(display+48));
    const auto image=registry.find({descriptor,0,0});
    assert(image==retained.back() && value.count==2);
    assert((1u<<unsigned(value.texture.tex0>>26&15u))==image->width &&
           (1u<<unsigned(value.texture.tex0>>30&15u))==image->height);
    const auto column=value.vertices[0].u/256;
    const auto columns=(value.vertices[1].u-value.vertices[0].u)/256;
    assert(columns==1 && column<source_width/16);
    assert(column==ld32(cpu.r[29].w[0]+24) && cpu.r[31].w[0]==0x14d554);
    const auto phase=column+1==source_width/16 ? movie::Column::last : movie::Column::more;
    assert(movie::movie_column(cpu,value)==phase);
    ++writer_calls;
    current.resize(std::size_t(upload_height)*64);
    for(unsigned i=column;i<column+columns;++i) {
        for(unsigned y=0;y<upload_height;++y)
            std::memcpy(current.data()+y*64,image->pixels->samples.data()+y*image->width+i*16,64);
        rows.push_back(current);
    }
    if(!unpublished_movie || !movie::extend_rectangle(draws.back(),value))draws.push_back(value);
    unpublished_movie=phase==movie::Column::more;
    return true;
}
void flush(Cpu &c) {
    assert(!native_execution && c.r[4].w[0]==display);
    const auto qwords=ld32(display+48);
    if(qwords) {
        assert(qwords==7 && current.size()==std::size_t(upload_height)*64);
        packets.emplace_back();std::copy_n(g_spr+bank,112,packets.back().begin());
        rows.push_back(current);++flushes;
    }
    bank^=8192;st32(display,kScratchpadBase+bank);st32(display+48,0);
}
void callee(Cpu &c,unsigned unit,unsigned entry,unsigned depth) {
    if(lifecycle_execution) {
        const bool chain=unit==0 && ((entry==69 && c.r[31].w[0]==0x14cdb0) ||
                                    (entry==73 && c.r[31].w[0]==0x14cf90));
        if(chain)assert(!native_execution);
        else lifecycle_events.push_back({unit,entry,c.r[4].w[0],c.r[5].w[0],c.r[6].w[0]});
        if(unit==0xb5 && entry==158) {
            assert(c.r[5].w[0]==0);std::fill_n(PS2_RAM+c.r[4].w[0],c.r[6].w[0],0);
        } else if(unit==0 && entry==69) {
            assert(c.r[4].w[0]==16 || (chain && c.r[4].w[0]==64));
            set32(c.r[2],heap_cursor);heap_cursor+=(c.r[5].w[0]+63u)&~63u;
        } else if(unit==0 && entry==73) {
            assert(c.r[4].w[0]>=0x1700000 && c.r[4].w[0]<heap_cursor);
        } else if(unit==0x98 && entry==121)set32(c.r[2],0x4560);
        else if(unit==0x98 && entry==203)set32(c.r[2],0x1680000);
        else if(unit==0x9a && entry==95)set32(c.r[2],0x1200);
        else if((unit==0x98 && (entry==46 || entry==47 || entry==251 || entry==377)) ||
                (unit==0x99 && entry==139) || (unit==0x9a && entry==64) ||
                (unit==0xa8 && (entry==92 || entry==93)))set32(c.r[2],0);
        else {std::fprintf(stderr,"unexpected lifecycle callee %x/%u\n",unit,entry);std::abort();}
        c.pc=c.r[31].w[0];return;
    }
    if(unit==2 && (entry==220 || entry==222)) {
        assert(!native_execution);retail_dimensions(c,entry==220?0x109f70:0x109fac,depth);return;
    }
    if(unit==3 && entry==138) {
        assert(!native_execution);retail_descriptor(c,0x10d288,depth);return;
    }
    if(unit==0x13 && (entry==129 || entry==146)) {
        (native_execution?native_movie:retail_movie)(c,entry==129?0x14d078:0x14d230,depth);return;
    }
    if(unit==4 && entry==119) {
        (native_execution?native_sprite:retail_sprite)(c,0x111844,depth);
        // Suspend at the completed source callback, after its immutable draw.
        if(native_execution && pause_enabled && draws.size()==1) {pause_enabled=false;c.pc=paused;}
        return;
    }
    if(unit==0x90 && entry>=207 && entry<=222) {
        assert(!native_execution);++graphics_calls;retail_builder(c,builder_pc(entry),depth);return;
    }
    if(unit==0x20) {
        assert(!native_execution && c.r[4].w[0]==loop);
        const auto pc=entry==210?0x182cb8:entry==211?0x182ce8:entry==216?0x182e10:0u;
        assert(pc);++graphics_calls;retail_texture(c,pc,depth);return;
    } else if(unit==0 && (entry==124 || entry==135)) {
        assert(!native_execution);++graphics_calls;
        if(entry==124)set32(c.r[2],0x2800);
    } else if(unit==1 && entry==259) {
        flush(c);
        if(pause_enabled && flushes==2) {pause_enabled=false;c.pc=paused;return;}
    } else if(unit==0xd && entry==131) {
        assert(!native_execution && movie::source::physical(c.r[4].w[0])==chain);++graphics_calls;
        assert(ld32(chain)==0x10000003u && ld32(chain+64)==0x10000004u);
        const auto shape=ld64(chain+48);
        const auto w=unsigned(shape&0xfffu),h=unsigned(shape>>32&0xfffu);
        assert(w==16 && h==upload_height);
        const auto ref=movie::source::physical(ld32(chain+148));
        current.assign(PS2_RAM+ref,PS2_RAM+ref+w*h*4);
    } else if(unit==3 && (entry==175 || entry==199)) {
        assert(!native_execution);++graphics_calls;
    } else if((unit==0x8f && (entry==132 || entry==149 || entry==253)) || (unit==0x90 && entry==314) ||
              (unit==0x8b && entry==123)) {
        ++graphics_calls;
    } else {std::fprintf(stderr,"unexpected callee %x/%u\n",unit,entry);std::abort();}
    c.pc=c.r[31].w[0];
}

void seed(bool native,unsigned width,unsigned height,bool alternate=false,unsigned record=0) {
    native_execution=native;source_width=width;source_height=height;upload_height=alternate?height/2:height;
    source_record=record;lifecycle_execution=false;bank=0;graphics_calls=pubs=flushes=0;rows.clear();retained.clear();retirements.clear();
    writer_calls=0;unpublished_movie=false;packets.clear();draws.clear();registry.clear();movie::native::image={};
    std::fill_n(PS2_RAM+loop,8192,0);std::fill_n(PS2_RAM+descriptor,320,0);
    std::fill_n(PS2_RAM+display,64,0);std::fill_n(g_spr,kScratchpadSize,0xcc);
    st32(display,kScratchpadBase);st16(0xade9f6,448);st32(gp-28688,width);st32(gp-28684,height);
    st32(loop+160,0x14cec0);st32(loop+192,0x14d034);st32(0x592ac0,record);
    st32(object+208,alternate);st32(object+200,9);
    st32(object+88,24000);st32(object+112,9000);
    st32(object+56,decoded);st32(object+68,width);st32(object+72,height);
    const auto scale=std::bit_cast<std::uint32_t>(width==160?4.f:width==320?2.f:1.f);
    st32(object+412,scale);st32(object+416,scale);
    for(unsigned c=0;c<width/16;++c)st32(object+228+c*4,chain);
    for(unsigned lane=0;lane<4;++lane)st32(object+388+lane*4,128);
    for(unsigned i=0;i<width*height;++i)st32(decoded+i*4,0x80123456u^(i*0x10307u));
}
Cpu execute() {
    static Cpu c;c={};set32(c.r[29],loop+160);set32(c.r[31],returned);set32(c.r[28],gp);c.budget=1000000;
    set32(c.r[4],decoded);set32(c.r[5],source_width);set32(c.r[6],source_height);set32(c.r[7],object);
    for(unsigned i=16;i<=23;++i)c.r[i].d[0]=0x12340000u+i;
    c.r[30].d[0]=0x13400000u;c.pc=0x14d3d0;
    for(unsigned i=0;i<100 && c.pc!=returned;++i) {
        if(c.pc==paused) {
            unpublished_movie=false; // checkpoint publishes the completed prefix
            if(std::exchange(restore_on_pause,false)) {
                const auto saved=registry.snapshot();const auto before=retained.back()->pixels->samples;
                const auto revision=retained.back()->revision;
                registry.restore(saved);retained.push_back(registry.find({descriptor,0,0}));
                assert(retained.back()->revision!=revision && retained.back()->pixels->samples==before);
                movie::native::image={};
            }
            c.pc=c.r[31].w[0];
        }
        (native_execution?native_movie:retail_movie)(c,c.pc&~kUnwind,0);
    }
    assert(c.pc==returned && c.r[29].w[0]==loop+160 && c.r[30].w[0]==0x13400000);
    for(unsigned i=16;i<=23;++i)assert(c.r[i].w[0]==0x12340000u+i);
    if(native_execution)assert(std::all_of(g_spr,g_spr+kScratchpadSize,[](auto x){return x==0xcc;}));
    return c;
}
void compare_draws(const std::vector<Packet> &expected) {
    assert(expected.size()==source_width/16 && packets.empty());
    unsigned draw_index=0;
    for(unsigned column=0;column<expected.size();++column) {
        assert(draw_index<draws.size());
        const auto &packet=expected[column];const auto &actual=draws[draw_index];
        const auto &left=actual.vertices[0],&right=actual.vertices[1];
        const unsigned columns=(right.u-left.u)/256,part=column-left.u/256;
        assert(columns && part<columns);
        if (part+1==columns) ++draw_index;
        const auto tex0=(load<std::uint64_t>(packet.data()+32)&~((15ull<<26)|0x3fffull))|
            (std::uint64_t(std::bit_width(retained.back()->width)-1)<<26);
        assert(actual.texture.tex0==tex0 && actual.topology==scene_source::WorldTopology::rectangle);
        assert(actual.textured && actual.blend && actual.fixed_uv && !actual.smooth && !actual.fog && !actual.antialias);
        unsigned rgba=0;
        for(unsigned lane=0;lane<4;++lane)rgba|=(load<unsigned>(packet.data()+16+4*lane)&255)<<(8*lane);
        for(unsigned v=0;v<2;++v) {
            const auto &vertex=actual.vertices[v];const auto uv=48+32*v,xyz=uv+16;
            assert(std::int64_t(left.x)*columns+(std::int64_t(right.x)-left.x)*(part+v)==
                   std::int64_t(load<unsigned>(packet.data()+xyz)&65535)*columns &&
                   vertex.y==(load<unsigned>(packet.data()+xyz+4)&65535) &&
                   vertex.z==load<unsigned>(packet.data()+xyz+8) &&
                   unsigned(left.u)+(part+v)*256==((load<unsigned>(packet.data()+uv)+column*256)&16383) &&
                   vertex.v==(load<unsigned>(packet.data()+uv+4)&16383) &&
                   vertex.rgba==rgba && vertex.q==1.f);
        }
    }
    assert(draw_index==draws.size());
}
void ordinary(bool alternate=false) {
    for(unsigned width:{16u,160u,320u,640u})for(unsigned height:{224u,448u}) {
        seed(false,width,height,alternate);execute();const auto reference=rows;
        const auto expected=packets;
        assert(reference.size()==width/16);
        seed(true,width,height,alternate);execute();
        assert(rows==reference && draws.size()==1 && pubs==1 && writer_calls==width/16 && !graphics_calls);
        assert(registry.find({descriptor,0,0})==retained[0]);
        compare_draws(expected);
    }
}
void movie_submission_boundaries() {
    // All forty authored records and the caller's saved stack bytes persist
    // after return, including the writer's stack below the record array.
    constexpr auto bytes=8192u;
    std::array<std::uint8_t,bytes> expected_stack;
    seed(true,640,448);
    std::fill_n(PS2_RAM+loop-4096,4096,0xa5);
    const auto expected=execute();
    std::copy_n(PS2_RAM+loop-4096,bytes,expected_stack.begin());
    seed(true,640,448);
    std::fill_n(PS2_RAM+loop-4096,4096,0xa5);
    pause_enabled=true;
    const auto actual=execute();
    assert(actual.pc==expected.pc && actual.budget==expected.budget &&
        std::memcmp(actual.r,expected.r,sizeof(actual.r))==0 &&
        std::memcmp(actual.f,expected.f,sizeof(actual.f))==0 &&
        std::equal(expected_stack.begin(),expected_stack.end(),PS2_RAM+loop-4096));
    const auto &first=draws.front(),&rest=draws.back();
    assert(writer_calls==40 && draws.size()==2 &&
        first.vertices[1].u-first.vertices[0].u==256 &&
        rest.vertices[1].u-rest.vertices[0].u==39*256);
    for(const auto change:{0,1,2,3,4,5}) {
        auto old=first;auto next=rest;
        switch(change) {
        case 0: ++next.frame;break;
        case 1: ++next.vertices[0].x;break;
        case 2: ++next.vertices[1].z;break;
        case 3: next.material.contexts[0].fields=scene_source::WorldMaterialContext::blend;break;
        case 4: ++next.texture.image.part;break;
        case 5: next=first;break; // resubmission starts at column zero
        }
        assert(!movie::extend_rectangle(old,next) && old.vertices[1].x==first.vertices[1].x);
    }
    auto complete=first;
    assert(movie::extend_rectangle(complete,rest) &&
        complete.vertices[1].u-complete.vertices[0].u==40*256);
}

void deferred_pixels() {
    seed(true,32,16,true);
    Cpu c{};
    set32(c.r[30],loop);set32(c.r[19],object);
    set32(c.r[22],source_width);set32(c.r[18],source_height);set32(c.r[21],upload_height);
    st32(loop+16,display);st32(loop+32,decoded);
    st64(descriptor+32,(6ull<<26)|(3ull<<30));
    constexpr unsigned clipped=decoded+8*64, visible=decoded+(16+7)*64;
    bool clipped_done=false, visible_done=false;
    publish_ram_probe(clipped,4,[&](std::uint8_t *out) { std::fill_n(out,4,0xa5);clipped_done=true; });
    movie::begin_native(c);
    assert(pubs==1 && !clipped_done);
    publish_ram_probe(visible,4,[&](std::uint8_t *out) { std::fill_n(out,4,0x68);visible_done=true; });
    movie::begin_native(c);
    assert(pubs==2 && !clipped_done && visible_done);
    assert(ld32(clipped)==0xa5a5a5a5u && clipped_done);
    const auto &pixels=retained.back()->pixels->samples;
    assert(pixels[7*retained.back()->width+16]==0x68686868u);
}

void lifetime() {
    seed(true,640,448);execute();const auto old=retained[0];
    const auto old_samples=old->pixels->samples;
    execute();assert(retained.size()==2 && retained.back()==old);
    st32(decoded,ld32(decoded)^0x00ffffff);execute();
    const auto changed=retained.back();
    assert(changed!=old && registry.find({descriptor,0,0})==changed && changed->revision!=old->revision);
    assert(old->pixels->samples==old_samples && changed->pixels->samples[0]==(old_samples[0]^0x00ffffff));
    // A real descriptor lifetime reset revokes only the next lookup, never
    // the already retained image from a queued consumer.
    registry.release_object(descriptor);
    assert(!registry.find({descriptor,0,0}));
    execute();
    assert(retained.back()->revision!=changed->revision && old->pixels->samples==old_samples);
    seed(true,320,224);execute();
    assert(old->pixels->samples==old_samples && old->revision!=retained[0]->revision);
}
void geometry() {
    // Exercise the real authored geometry at every full-raster integer
    // profile, including a split queue and the non-filtered 1:1 path.
    for(unsigned width:{160u,320u,640u}) {
        const auto scale=640u/width,height=448u/scale;
        seed(true,width,height);
        pause_enabled=true;
        execute();
        assert(draws.size()==2);
        for(auto draw:draws) {
            const auto before=draw.vertices;
            movie::sample_enlarged_frame(draw);
            assert(!draw.linear_cell); // the viewport owner must authorize it
            draw.projection=screen_source::Projection::viewport;
            movie::sample_enlarged_frame(draw);
            assert(bool(draw.linear_cell)==(scale>1));
            if(scale>1) {
                assert((*draw.linear_cell==std::array<std::uint16_t,4>{0,0,
                    std::uint16_t(width-1),std::uint16_t(height-1)}));
                for(unsigned i=0;i<2;++i) {
                    assert(draw.vertices[i].u==before[i].u+8-8/scale &&
                           draw.vertices[i].v==before[i].v+8-8/scale);
                    assert(draw.vertices[i].x==before[i].x && draw.vertices[i].y==before[i].y);
                }
            }
        }
    }
    const auto change=[] {
        st32(object+404,47);st32(object+408,17);
        st32(object+412,std::bit_cast<std::uint32_t>(.5f));
        st32(object+416,std::bit_cast<std::uint32_t>(2.f));
        for(unsigned lane=0;lane<4;++lane)st32(object+388+lane*4,lane==3?64:lane+1);
    };
    seed(false,320,224);change();execute();const auto expected=packets;const auto reference=rows;
    seed(true,320,224);change();execute();compare_draws(expected);assert(rows==reference && draws.size()==1);
    auto skewed=draws.front();
    skewed.projection=screen_source::Projection::viewport;
    movie::sample_enlarged_frame(skewed);
    assert(!skewed.linear_cell);
    // Compare every authored edge under skewed subpixel spacing and wrap.
    for (const auto [scale,origin]:{std::pair{.501f,47u},std::pair{1.f,2320u}}) {
        const auto profile=[&] {
            st32(object+404,origin);st32(object+412,std::bit_cast<std::uint32_t>(scale));
        };
        seed(false,320,224);profile();execute();const auto reference_packets=packets;
        seed(true,320,224);profile();execute();compare_draws(reference_packets);
        assert(draws.size()>1);
    }
}
void lifecycle() {
    for(unsigned width:{160u,320u,640u})for(bool audio:{false,true})for(bool alternate:{false,true}) {
        std::vector<std::array<unsigned,5>> expected_events;
        std::array<std::uint8_t,420> expected_object{};
        for(bool native:{false,true}) {
            seed(native,width,224,alternate);st32(object+212,audio);st32(object+204,alternate);
            st32(gp-28680,30);heap_cursor=0x1700000;lifecycle_events.clear();lifecycle_execution=true;
            Cpu c{};set32(c.r[29],0x1d00000);set32(c.r[28],gp);set32(c.r[31],returned);
            set32(c.r[4],object);set32(c.r[5],0x414000);c.budget=1000000;
            (native?native_lifecycle:retail_lifecycle)(c,0x14cc18,0);
            assert(c.pc==returned && c.r[29].w[0]==0x1d00000 && ld32(object+216)==1 &&
                   ld32(object+224)==0 && ld32(object+56)==0 && ld32(gp-28692)==1);
            if(!native)std::copy_n(PS2_RAM+object,420,expected_object.begin());
            else {
                assert(std::equal(expected_object.begin(),expected_object.begin()+228,PS2_RAM+object));
                assert(std::equal(expected_object.begin()+388,expected_object.end(),PS2_RAM+object+388));
            }
            // A decoded frame exists when the real owner reaches teardown.
            st32(object+56,decoded);set32(c.r[4],object);set32(c.r[31],returned);
            (native?native_lifecycle:retail_lifecycle)(c,0x14cf30,0);
            assert(c.pc==returned && c.r[29].w[0]==0x1d00000 && ld32(gp-28692)==0);
            // Volatile call arguments are irrelevant to unary callbacks; retain
            // only the ABI parameters each selected source function consumes.
            for(auto &event:lifecycle_events) {
                if(event[0]==0 && event[1]==73)event[3]=event[4]=0;
                else if(event[0]==0x98 && (event[1]==121 || event[1]==203 || event[1]==47 || event[1]==251 || event[1]==377))event[3]=event[4]=0;
                else if((event[0]==0x99 && event[1]==139) || (event[0]==0x9a && event[1]==64))event[4]=0;
                else if(event[0]==0x9a && event[1]==95)event[2]=event[3]=event[4]=0;
                else if(event[0]==0xa8)event[2]=event[3]=event[4]=0;
                else if(event[0]==0 && event[1]==69)event[4]=0;
            }
            if(!native)expected_events=lifecycle_events;
            else assert(lifecycle_events==expected_events);
            lifecycle_execution=false;
        }
    }
}
void guards() {
    seed(true,640,448);st8(0x94b538,ld8(0x94b538)^1);
    bool refused=false;try{execute();}catch(const std::runtime_error&){refused=true;}
    assert(refused && rows.empty());st8(0x94b538,ld8(0x94b538)^1);
}
}
namespace ps2::renderer::at1_fmv {
const subtitles::Movie *active_subtitles(unsigned record,unsigned picture,unsigned rate) noexcept {
    if (!decorate) return nullptr;
    assert(record==35 && picture!=subtitles::no_picture);
    static const auto movie=[&] {
        subtitles::Movie track{};
        track.record=record;track.rate=rate;track.frames=picture+1;track.width=640;track.height=448;
        subtitles::Patch patch{};
        patch.first=picture;patch.end=picture+1;patch.x=5;patch.y=7;patch.w=patch.h=1;
        static constexpr std::array<std::uint8_t,2> texel{0,255};
        patch.la=texel;patch.opacity=std::span(texel).last(1);
        track.patches.push_back(std::move(patch));
        return track;
    }();
    return &movie;
}
}
// Compare this fixture against each revision's production headers with an
// optimized compiler. The sink owns the published allocation like the FIFO.
static void benchmark_frames(bool captions,const char *output) {
    seed(true,640,448,false,35);
    decorate=captions;
    static std::vector<std::uint32_t> last_frame;
    movie::native::submit_pixels.store(+[](Cpu&,unsigned,movie::native::CompactPixels &&payload) {
        assert(payload.valid());
        last_frame=std::move(payload.words);
        movie::native::expand_compact_pixels(last_frame,payload.width,payload.height,
                                            payload.layout.width,payload.layout.height);
        return true;
    });
    Cpu c{};
    set32(c.r[30],loop);set32(c.r[19],object);set32(c.r[20],display);
    set32(c.r[22],source_width);set32(c.r[18],source_height);set32(c.r[21],upload_height);
    st32(loop+32,decoded);
    const auto frame=[&](unsigned i) {
        st32(decoded+i*4,0x88202020u^i);
        movie::initialize_native_descriptor(c);
        movie::begin_native(c);
    };
    for (unsigned i=0;i<20;++i) frame(i);
    constexpr unsigned frames=500;
    const auto start=std::clock();
    for (unsigned i=0;i<frames;++i) frame(i);
    std::printf("frames=%u cpu_ms=%.3f\n",frames,1000.*(std::clock()-start)/CLOCKS_PER_SEC);
    std::ofstream file(output,std::ios::binary);
    file.write(reinterpret_cast<const char *>(last_frame.data()),last_frame.size()*sizeof(last_frame[0]));
    file.close();
    assert(file && last_frame.size()==1024*512);
}

int main(int argc,char **argv) {
    assert(argc==3 || argc==4);std::ifstream input(argv[1],std::ios::binary);
    input.seekg(0x1000);input.read(reinterpret_cast<char *>(PS2_RAM+0x100000),9938616);
    assert(input);
    at1_tim2_transfer::submit.store(publish);at1_tim2_transfer::retire.store(retire);screen_source::submit.store(draw);
    movie::native::submit_pixels.store(publish_owned);
    const std::string test=argv[2];
    if (argc==4) {
        if (test!="bench" && test!="bench-captions") return 2;
        benchmark_frames(test=="bench-captions",argv[3]);
        return 0;
    }
    if(test=="lifecycle")lifecycle();
    else if(test=="ordinary")ordinary();
    else if(test=="alternate")ordinary(true);
    else if(test=="lifetime")lifetime();
    else if(test=="deferred-pixels")deferred_pixels();
    else if(test=="geometry")geometry();
    else if(test=="boundaries")movie_submission_boundaries();
    else if(test=="yield"){seed(true,640,448);pause_enabled=true;execute();assert(rows.size()==40 && draws.size()==2 && writer_calls==40 && !pause_enabled);}
    else if(test=="restore") {
        seed(true,640,448);
        st32(object+412,std::bit_cast<std::uint32_t>(.501f));
        pause_enabled=restore_on_pause=true;execute();
        assert(rows.size()==40 && draws.size()>1 && writer_calls==40 && pubs==1 && retained.size()==2 && !restore_on_pause);
    }
    else if(test=="guards")guards();
    else if(test=="subtitle") {
        seed(true,640,448,false,35);decorate=false;execute();const auto original=rows;
        seed(true,640,448,false,35);decorate=true;execute();
        std::uint32_t before,after;std::memcpy(&before,original[0].data()+(7*16+5)*4,4);
        std::memcpy(&after,rows[0].data()+(7*16+5)*4,4);assert(before!=after && after==((before&0xff000000u)|0xffffffu));
    } else return 2;
    std::printf("PASS %s\n",argv[2]);
}
