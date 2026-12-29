// Authored local Qmap records: staged RAM publication is byte- and register-
// exact against the ordinary EE stores to a scratchpad record, announces only
// the bytes it writes, at most twice per author, and still refreshes the
// resident mesh. Contended and noncanonical addresses retain EE access order.
#include "../../fixtures/ram_probe.hpp"
#include "at1_qmap_atlas.hpp"
#include "at1_repeat_surface.hpp"
#include "render/gpu/additive_ribbon.hpp"
#include "ee/hw.hpp"
#include "ipu/ipu.hpp"
#include "vu_micro.hpp"
#include <bit>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ps2 {
Cpu g_cpu{};
std::uint64_t frame_count() {return 0;}
bool preempt(Cpu &) {std::abort();}
void breakpoint(Cpu &,std::uint32_t) {std::abort();}
void dispatch(Cpu &,unsigned,unsigned) {std::abort();}
namespace vu {void code_changed() {std::abort();}}
namespace ipu {
std::uint32_t read32(std::uint32_t) {std::abort();}
std::uint64_t read64(std::uint32_t) {std::abort();}
void write32(std::uint32_t,std::uint32_t) {std::abort();}
}
namespace hw {
std::uint64_t g_slow_seq{};
std::uint32_t read_intc_stat() {std::abort();}
std::uint32_t read32(std::uint32_t) {std::abort();}
std::uint64_t read64(std::uint32_t) {std::abort();}
void write32(std::uint32_t,std::uint32_t) {std::abort();}
void write64(std::uint32_t,std::uint64_t) {std::abort();}
void read128(std::uint32_t,Reg128 &) {std::abort();}
void write128(std::uint32_t,const Reg128 &) {std::abort();}
}
}
using namespace ps2;

namespace {
constexpr unsigned slot=0x1830000,asset=0x1840000,ram_base=0x1850000;
constexpr unsigned spr_record=kScratchpadBase+0x100,window=96;
std::vector<std::pair<unsigned,unsigned>> notices;
void observe(std::uint32_t at,unsigned bytes) {
    notices.emplace_back(at,bytes);
    at1_geometry::world_resource_written(at,bytes);
}
void check(bool value,const std::string &what) {if(!value)throw std::runtime_error(what);}
struct Pose {float x0,y0,z,x1,y1,u0,v0,u1,v1;};

void fill(unsigned record,std::uint8_t salt) {
    std::array<std::uint8_t,window> bytes;
    for(unsigned i=0;i<window;++i)bytes[i]=std::uint8_t(i*37+salt);
    if(record<kRamSize)copy_to_ram(record,bytes.data(),window);
    else for(unsigned i=0;i<window;++i)st8(record+i,bytes[i]);
}
std::array<std::uint8_t,window> bytes(unsigned record) {
    std::array<std::uint8_t,window> out;
    for(unsigned i=0;i<window;++i)out[i]=ld8(record+i);
    return out;
}
Cpu seed(unsigned record,const Pose &p,bool aliased) {
    Cpu c{};
    st32(slot+36,record);
    if(!aliased)for(unsigned i=0;i<16;++i)st8(asset+i,std::uint8_t(0xa0+i));
    set32(c.r[4],slot);set32(c.r[5],0x5a);set32(c.r[6],aliased ? record : asset);
    const auto bits=[](float v){return std::bit_cast<std::uint32_t>(v);};
    c.f[12]=bits(p.x0);c.f[13]=bits(p.y0);c.f[14]=bits(p.z);c.f[15]=bits(p.x1);c.f[16]=bits(p.y1);
    c.f[17]=bits(p.u0);c.f[18]=bits(p.v0);c.f[19]=bits(p.u1);c.f[1]=bits(p.v1);
    return c;
}
template<unsigned Kind> void author(Cpu &c) {
    using namespace at1_qmap_atlas;
    if constexpr(Kind==0){author_local_sprite(c);finish_local_sprite(c);}
    else if constexpr(Kind==1)author_local_quad(c);
    else if constexpr(Kind==2)author_local_compact_plain_pair(c);
    else if constexpr(Kind==3)author_local_compact_quad(c);
    else {author_local_compact_pair(c);finish_local_compact_pair(c);}
}
void same_cpu(const Cpu &a,const Cpu &b,unsigned record_a,unsigned record_b,const std::string &what) {
    for(unsigned i=0;i<32;++i) {
        Reg128 x=a.r[i],y=b.r[i];
        if(x.w[0]==record_a && y.w[0]==record_b)x.w[0]=y.w[0];
        check(!std::memcmp(&x,&y,sizeof x),what+" GPR "+std::to_string(i));
    }
    check(!std::memcmp(a.f,b.f,sizeof a.f),what+" FPR");
    check(a.budget==b.budget && a.fcr31==b.fcr31,what+" budget/fcr31");
}

template<unsigned Kind> void run() {
    const auto name="kind "+std::to_string(Kind);
    const unsigned record=ram_base+0x1000*Kind;
    // One RecordStores window per author function: 0,4 have two.
    constexpr unsigned authors=(Kind==0 || Kind==4) ? 2u : 1u;
    const std::array<Pose,3> poses{{
        {12,16,2,96,80,8,12,40,44},{-30,7,5,41,90,3,9,61,33},{12,16,2,96,80,8,12,40,44}}};
    // Warm-up admits the mesh owner, which installs the RAM write observer.
    {fill(record,0x11);auto c=seed(record,poses[0],false);author<Kind>(c);}
    for(const bool aliased:{false,true})
    for(unsigned n=0;n<poses.size();++n) for(const std::uint8_t salt:{std::uint8_t(0x11),std::uint8_t(0xee)}) {
        const auto what=name+(aliased ? " aliased" : "")+" pose "+std::to_string(n)+" salt "+std::to_string(salt);
        fill(record,salt);fill(spr_record,salt);
        const auto before=bytes(record);
        scene_source::world_write_observer.store(observe);
        notices.clear();
        auto staged=seed(record,poses[n],aliased);author<Kind>(staged);
        const auto announced_by_author=notices;
        auto direct=seed(spr_record,poses[n],aliased);author<Kind>(direct);
        const auto after=bytes(record);
        check(after==bytes(spr_record),what+" record bytes");
        same_cpu(staged,direct,record,spr_record,what);
        // Each announced byte lies in the record; every changed byte is
        // announced, and an authored run is announced once, not per field.
        std::array<bool,window> announced{};
        for(const auto &[at,size]:announced_by_author) {
            check(at>=record && at+size<=record+window,what+" notice outside record");
            for(unsigned i=0;i<size;++i)announced[at-record+i]=true;
        }
        for(unsigned i=0;i<window;++i)
            check(after[i]==before[i] || announced[i],what+" unannounced byte "+std::to_string(i));
        check(!announced_by_author.empty() && announced_by_author.size()<=2*authors,what+" per-field notices");
        const auto mesh=at1_qmap_atlas::world_geometry<Kind>(record);
        check(mesh && mesh->vertices[0].local[0]==poses[n].x0 &&
              mesh->vertices[0].uv[0]==poses[n].u0,what+" resident mesh");
    }
    // Gap bytes are never part of any authored publication.
    fill(record,0x11);const auto gaps=bytes(record);
    notices.clear();
    {auto c=seed(record,poses[1],false);author<Kind>(c);}
    std::array<bool,window> announced{};
    for(const auto &[at,size]:notices)for(unsigned i=0;i<size;++i)announced[at-record+i]=true;
    const auto unwritten=[&](unsigned i){check(!announced[i] && ld8(record+i)==gaps[i],name+" gap "+std::to_string(i));};
    if constexpr(Kind==2)unwritten(29);
    if constexpr(Kind==3)unwritten(49);
    if constexpr(Kind==4)for(unsigned i=26;i<44;++i)unwritten(i);
    for(unsigned i=(std::array{45u,77u,39u,59u,52u}[Kind]);i<window;++i)unwritten(i);
}

constexpr Pose compact_pose{12,16,2,96,80,8,12,40,44};
constexpr unsigned compact_record=ram_base+0x2000,unrelated=0x1870000;

struct CaptureBytes final : DeviceRamBytes {
    mutable std::size_t copied{};
    bool readable() const override {return true;}
    void copy(std::size_t,std::size_t,std::span<std::uint8_t> out) const override {
        copied+=out.size();
        std::fill(out.begin(),out.end(),0x73);
    }
};

void projected_record() {
    fill(compact_record,0x11);
    auto c=seed(compact_record,compact_pose,false);
    set32(c.r[6],compact_record-1);
    auto pixels=std::make_shared<CaptureBytes>();
    publish_device_ram(compact_record-1,21,pixels);
    author<2>(c);
    // The material halfword straddles the record. The guest stores all 20
    // overlapping bytes before this load, so only the leading byte is copied.
    check(ld16(compact_record+20)==0x8073,"projected material halfword");
    check(pixels->copied==1,"material read copied already overwritten device bytes");
}

void projected_operands() {
    fill(compact_record,0x11);
    auto c=seed(compact_record,compact_pose,false);
    std::vector<unsigned> completed;
    publish_ram_probe(asset,2,[&](std::uint8_t *out) {
        completed.push_back(ld16(compact_record+4));
        out[0]=0xbc;out[1]=0x9a;
    });
    publish_ram_probe(compact_record+6,2,[&](std::uint8_t *out) {
        completed.push_back(ld16(compact_record+4)+100);
        out[0]=0xef;out[1]=0xbe;
    });
    publish_ram_probe(unrelated,1,[&](std::uint8_t *out) {
        completed.push_back(300);*out=0x12;
    });
    author<2>(c);
    const auto ordered=completed;
    ram_observe(unrelated,1);
    check(ordered==std::vector<unsigned>{12},"the source must be read after the first store, the overwritten field must stay unread");
    check(ld16(compact_record+6)==16 && ld16(compact_record+20)==0x9abc,"projected operand values");

    auto next=seed(compact_record,compact_pose,false);
    auto pixels=std::make_shared<CaptureBytes>();
    publish_device_ram(unrelated,1,pixels);
    notices.clear();
    author<2>(next);
    const auto runs=notices.size();
    const auto copied=pixels->copied;
    ram_observe(unrelated,1);
    check(copied==0 && pixels->copied==1,"an unrelated projection must remain pending");
    check(runs>0 && runs<=2,"unrelated device RAM must not prevent coalescing");
}

void atlas_at_ram_end() {
    // The full quad ends at its last fog byte. Alignment padding is not
    // part of the authored record and cannot decide whether UVs are clamped.
    constexpr auto layout=at1_qmap_records::layouts[1];
    constexpr unsigned end=kRamSize-layout.bytes,descriptor=asset+64;
    auto c=seed(end,compact_pose,false);
    set32(c.r[5],0);
    st32(slot,descriptor);
    st8(slot+32,1);
    st32(descriptor,asset);
    st16(descriptor+8,0);
    st32(descriptor+12,50);
    constexpr std::array<std::uint16_t,7> row{7,8,12,40,44,33,33};
    copy_to_ram(asset,row.data(),sizeof row);
    author<1>(c);
    const auto cell=at1_qmap_atlas::source_cell(slot,end,1);
    const auto mesh=at1_qmap_atlas::world_geometry<1>(end);
    check(cell && mesh && at1_qmap_records::atlas_bounds(*mesh,*cell)==std::array{8,12,40,44},
          "exact quad extent lost its atlas clamp");
    st32(slot+36,end+1);
    check(!at1_qmap_atlas::source_cell(slot,end+1,1),"truncated quad admitted an atlas cell");
}

template<unsigned Kind> void mirrored_cell() {
    // A mirrored Type 50 row has decreasing inclusive U and signed width.
    // Losing the whole cell also leaves the *vertical* bilinear taps unbound.
    constexpr auto record=ram_base+Kind*0x1000,descriptor=asset+64;
    auto c=seed(record,{0,0,2,48,107,109,7,62,113},false);
    st32(slot,descriptor);st8(slot+32,Kind);
    st32(descriptor,asset);st16(descriptor+8,0);st32(descriptor+12,50);
    constexpr std::array<std::int16_t,7> row{7,109,7,62,113,-48,107};
    copy_to_ram(asset,row.data(),sizeof row);
    author<Kind>(c);
    const auto mesh=at1_qmap_atlas::world_geometry<Kind>(record);
    const auto cell=at1_qmap_atlas::source_cell(slot,record,Kind);
    check(cell && mesh && at1_qmap_records::atlas_bounds(*mesh,*cell)==std::array{62,7,109,113},
          "mirrored strip lost its atlas clamp");
    check(mesh->vertex(0).uv[0]==109 && mesh->vertex(1).uv[0]==63,"mirrored source UV changed");
    st16(asset+10,48);
    check(!at1_qmap_atlas::source_cell(slot,record,Kind),"wrong mirror sign admitted");
    st16(asset+10,std::uint16_t(-47));
    check(!at1_qmap_atlas::source_cell(slot,record,Kind),"wrong mirror width admitted");
    st16(asset+2,108);
    const auto shifted=at1_qmap_atlas::source_cell(slot,record,Kind);
    check(shifted && !at1_qmap_records::atlas_bounds(*mesh,*shifted),"unrelated mirrored row admitted");
}

void atlas_orientations() {
    using namespace at1_qmap_records;
    scene_source::WorldGeometry mesh;
    // The mirrored page-edge variant still owns the entire V interval.
    // Cell admission alone cannot certify a mismatched mesh.
    std::array<std::int16_t,7> row{7,255,96,119,255,-136,160};
    const auto read_cell=[&] { return cell(reinterpret_cast<const std::uint8_t *>(row.data())); };
    const auto edge=read_cell();
    check(edge && edge->left==255 && edge->right==119,"lost page-edge mirror");
    mesh.count=2;mesh.topology=scene_source::WorldTopology::rectangle;
    mesh.vertices[0].uv={255,96};mesh.vertices[1].uv={120,256};
    check(atlas_bounds(mesh,*edge)==std::array{119,96,255,255},"mirrored page-edge bounds");
    mesh.vertices[1].uv[1]=255;
    check(!atlas_bounds(mesh,*edge),"wrong page-edge UV admitted");
    row[5]=-135;
    check(!read_cell(),"wrong page-edge width admitted");
    row[1]=254;
    check(!read_cell(),"interior mirror accepted a delta");
    row[1]=255;row[5]=-136;row[6]=159;
    check(!read_cell(),"wrong page-edge height admitted");
    for(bool rectangle:{false,true})for(bool flip_u:{false,true})for(bool flip_v:{false,true})
        for(bool rotate:{false,true}) {
        mesh.count=rectangle ? 2 : 4;
        mesh.topology=rectangle ? scene_source::WorldTopology::rectangle : scene_source::WorldTopology::strip;
        const Cell cell{8,12,40,44};
        for(unsigned i=0;i<mesh.count;++i) {
            const unsigned corner=rectangle ? i*3 : i;
            const bool u=bool(corner&(rotate ? 2u : 1u))!=flip_u;
            const bool v=bool(corner&(rotate ? 1u : 2u))!=flip_v;
            mesh.vertices[i].uv={u ? 41.f : 8.f,v ? 45.f : 12.f};
        }
        check(atlas_bounds(mesh,cell)==std::array{8,12,40,44},"oriented atlas cell lost bounds");
        mesh.vertices[0].uv[1]+=.5f;
        check(!atlas_bounds(mesh,cell),"partial atlas cell admitted");
        mesh.vertices[0].uv=mesh.vertices[1].uv;
        check(!atlas_bounds(mesh,cell),"duplicate atlas corner admitted");
        if(!rectangle) {
            mesh.vertices[3].uv=mesh.vertices[2].uv;
            check(!atlas_bounds(mesh,cell),"folded atlas strip admitted");
        }
    }
}

void repeated_relief() {
    using namespace scene_source;
    struct Mesh {std::shared_ptr<const WorldGeometry> geometry;};
    const auto make=[](float shift,bool second,float offset) {
        auto mesh=std::make_shared<WorldGeometry>();
        mesh->count=3;mesh->revision=1;mesh->topology=WorldTopology::strip;
        for(unsigned i=0;i<3;i++) {
            auto &v=mesh->vertices[i];
            v.local={shift+float(i==1),float(second && i==2),i==2 ? (second ? -1.f : 1.f) : 0.f,1};
            v.uv={.75f+float(i==1)*.5f+offset,.75f+float(i==2)*.5f};
            v.extra={second ? 64.f : 128.f,128,128,128};
        }
        return Mesh{mesh};
    };
    // The third strip touches vertex 1 of the first two but shares no edge.
    std::vector<Mesh> shapes{make(0,false,0),make(0,true,.25f),make(1,true,0),make(8,true,0)};
    // A repeat sampler is periodic on both sides of the unit tile. An
    // integer UV translation must not change the seam admission proof, and
    // a separate tile translation of either strip is still equivalent.
    std::array<std::shared_ptr<const WorldGeometry>,2> positive;
    for (const auto &[u,v] : std::array{std::pair{0.f,0.f},std::pair{-2.f,-2.f},
                                       std::pair{-2.f,0.f},std::pair{0.f,-2.f}}) {
        std::array<Mesh,2> shifted{make(0,false,0),make(0,true,.25f)};
        for (auto &item:shifted) {
            auto mesh=std::make_shared<WorldGeometry>(*item.geometry);
            for (unsigned i=0;i<mesh->count;++i) {
                mesh->vertices[i].uv[0]+=u;
                mesh->vertices[i].uv[1]+=v;
            }
            item.geometry=std::move(mesh);
        }
        const auto untouched=shifted[0].geometry;
        hip_scene::prepare_repeat_surface(std::span<Mesh>(shifted));
        const auto &a=shifted[0].geometry->repeat_surface,&b=shifted[1].geometry->repeat_surface;
        check(a && b,"integer-equivalent negative tile phase missed a repeat seam");
        for (unsigned i=0;i<2;++i)
            check(a->vertex(i).uv==b->vertex(i).uv && a->vertex(i).extra[0]==96 &&
                  a->vertex(i).local==untouched->vertex(i).local,"negative phase repair changed common edge");
        check(shifted[0].geometry->same_vertices(*untouched),"negative phase source chart changed");
        if(!positive[0])positive={a,b};
        else check(a->same_vertices(*positive[0]) && b->same_vertices(*positive[1]),
                   "periodic source phase produced different raster vertices");
        // Turning the mismatch into an exact integer phase must still retire
        // the repaired chart; no smoothing when the original edge tiles.
        shifted[1]=make(0,true,1);
        auto whole=std::make_shared<WorldGeometry>(*shifted[1].geometry);
        for (unsigned i=0;i<whole->count;++i) {
            whole->vertices[i].uv[0]+=u;whole->vertices[i].uv[1]+=v;
        }
        shifted[1].geometry=std::move(whole);
        hip_scene::prepare_repeat_surface(std::span<Mesh>(shifted));
        check(!shifted[0].geometry->repeat_surface && !shifted[1].geometry->repeat_surface,
              "an integer-equivalent seam was unnecessarily reprojected");
    }
    const auto point_only=shapes[2].geometry;
    const auto original=shapes.front().geometry;
    hip_scene::prepare_repeat_surface(std::span(shapes));
    const auto &left=shapes[0].geometry->repeat_surface,&right=shapes[1].geometry->repeat_surface;
    check(left && right && !shapes[3].geometry->repeat_surface,"missed seam or changed disconnected mesh");
    check(shapes[2].geometry==point_only && !point_only->repeat_surface,
          "point-only contact merged unrelated repeat surfaces");
    for(unsigned i=0;i<2;++i)
        check(left->vertex(i).uv==right->vertex(i).uv && left->vertex(i).extra[0]==96 &&
              left->vertex(i).local==original->vertex(i).local,"repeat edge split");
    check(original->vertex(0).extra[0]==128 && !original->repeat_surface,"source stream modified");
    auto translucent=std::make_shared<WorldGeometry>(*point_only);
    for(unsigned i=0;i<translucent->count;++i)translucent->vertices[i].extra[3]=64;
    shapes[2].geometry=translucent;
    hip_scene::prepare_repeat_surface(std::span(shapes));
    check(shapes[0].geometry->repeat_surface && shapes[1].geometry->repeat_surface &&
          shapes[2].geometry==translucent && !translucent->repeat_surface,
          "unrelated translucent strip vetoed an opaque repeat edge");
    shapes[1]=make(0,true,1);
    hip_scene::prepare_repeat_surface(std::span(shapes));
    check(!shapes[0].geometry->repeat_surface && !shapes[1].geometry->repeat_surface,
          "whole repeat or stale surface variant");
}

void cap_margin() {
    using namespace at1_room_qmap;
    const auto make=[](unsigned image,bool paired) {
        Plan plan;
        auto add=[&](unsigned texture,float height,std::array<std::array<float,2>,4> uv) {
            PlacedTile tile;
            tile.kind=1;tile.texture=texture;
            auto mesh=std::make_shared<scene_source::WorldGeometry>();
            mesh->count=4;mesh->revision=1;mesh->topology=scene_source::WorldTopology::strip;
            for(unsigned i=0;i<4;i++) {
                mesh->vertices[i].uv=uv[i];
                mesh->vertices[i].local={uv[i][0],uv[i][1],-3*uv[i][1],1};
            }
            tile.spatial.kind=scene_source::qmap_quad;
            tile.spatial.anchor={4,height,9,1};
            tile.spatial.mesh.geometry=mesh;
            plan.append(std::move(tile));
        };
        add(1,20,{{{1,8},{26,15},{1,38},{26,45}}});
        add(image,paired ? 20 : 21,{{{26,15},{51,8},{26,45},{51,38}}});
        add(1,0,{{{6,9},{26,3},{26,15},{46,9}}});
        plan.seal();
        return plan.segments.front().visibility->placement(2).mesh.geometry;
    };
    const auto cap=make(1,true);
    check(cap->vertex(1).uv[1]==0 && cap->vertex(1).local[2]==0 && cap->vertex(2).uv[1]==15 &&
          cap->vertex(0).local[2]==-27 && cap->vertex(3).local[2]==-27,"block cap or side seam");
    check(make(2,true)->vertex(1).uv[1]==3 && make(1,false)->vertex(1).uv[1]==3,
          "unrelated side panels changed the top");
}

void additive_loop() {
    using namespace ps2::renderer::gpu::hw;
    struct Vertex {float x,y,s,t,q=1,r=80,g=100,b=128;};
    for(unsigned n:{6u,10u,16u})for(bool reverse:{false,true}) {
        const auto station=[&](unsigned i,float t) {
            const float a=6.2831853f*float(i%n)/n;
            return Vertex{std::cos(a),std::sin(a)+t,float(reverse ? n-i : i)/(n+1),t};
        };
        std::vector<Vertex> strip;
        for(unsigned i=0;i<n;++i) {
            const auto a=station(i,0),b=station(i,1),c=station(i+1,0),d=station(i+1,1);
            strip.insert(strip.end(),{a,b,c,c,b,d});
        }
        const auto apply=[](auto &v) {
            return close_additive_ribbon(std::span(v),[](const Vertex &){return true;});
        };
        auto broken=strip;
        broken.back().x+=1;
        check(!apply(broken) && broken.front().s==strip.front().s,"open ribbon changed");
        broken=strip;
        broken[5].q=2;
        check(!apply(broken),"perspective ribbon changed");
        check(apply(strip)==6*n && std::abs(strip.front().s-strip.back().s)==1 &&
              strip.front().r==0 && strip.back().b==0 && strip[n].r>0,"closed ribbon seam");
        check(!apply(strip),"ribbon adjusted twice");
    }
}

void ground_seam() {
    // Two matching neighbors surround a slightly steeper tile. All three
    // share the same local depth at the anchor. A later draw would otherwise
    // alternate between covering the fringe and failing the depth test.
    using namespace at1_room_qmap;
    const auto band=[](float slope,float offset) {
        auto mesh=std::make_shared<scene_source::WorldGeometry>();
        mesh->count=4;mesh->revision=1;mesh->topology=scene_source::WorldTopology::strip;
        for(unsigned i=0;i<4;++i) {
            const float y=i<2 ? -32.f : 4.f;
            mesh->vertices[i].local={i%2 ? 24.f : -24.f,y,offset+slope*y,1.f};
        }
        return mesh;
    };
    const auto middle=band(-3.125f,-5.f);
    const auto build=[&](float height,float gap,float right_slope,float bias) {
        Plan plan;
        for(unsigned i:{1u,2u,0u}) {
            PlacedTile tile;
            tile.kind=1;
            tile.spatial.kind=scene_source::qmap_quad;
            tile.spatial.anchor={gap*i,i==1 ? height : 0.f,8.f,1.f};
            tile.spatial.mesh.geometry=i==1 ? middle : band(i==0 ? -3.f : right_slope,bias);
            plan.append(std::move(tile));
        }
        plan.seal();
        return plan.segments.front().visibility->placement(0).mesh.geometry;
    };
    const auto aligned=build(0,32,-3,-5);
    check(aligned->vertex(0).local[2]==91.f && aligned->vertex(3).local[2]==-17.f,
          "ground sheet crosses the neighboring depth plane");
    check(middle->vertex(0).local[2]==95.f && aligned->variant!=middle->variant,
          "ground correction changed another use of the same mesh");
    check(build(2,32,-3,-5)==middle && build(0,96,-3,-5)==middle &&
          build(0,32,-3.5f,-5)==middle && build(0,32,-3,-7)==middle,
          "different layers or disconnected ground changed");
}

void mirrored_asset() {
    fill(compact_record,0x11);
    auto c=seed(compact_record,compact_pose,false);
    st8(compact_record-1,0x73);
    set32(c.r[6],0x20000000u | (compact_record-1));
    const auto before=hw::g_slow_seq;
    author<2>(c);
    check(ld16(compact_record+20)==0x8073 && ld8(compact_record+22)==ld8(compact_record+13),
          "mirrored material values");
    check(hw::g_slow_seq-before==2,"mirrored asset did not execute both EE slow-path reads");
}
}

int main() {
    try {
        run<0>();run<1>();run<2>();run<3>();run<4>();
        projected_record();projected_operands();mirrored_asset();
        atlas_at_ram_end();atlas_orientations();ground_seam();cap_margin();additive_loop();repeated_relief();
        mirrored_cell<0>();mirrored_cell<1>();mirrored_cell<2>();mirrored_cell<3>();mirrored_cell<4>();
    } catch(const std::exception &error) {
        std::fprintf(stderr,"%s\n",error.what());
        return 1;
    }
    std::puts("qmap local records: exact");
}
