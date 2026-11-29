#include "at1_encounter_hud.hpp"
#include "at1_hud_canvas.hpp"
#include "at1_encounter_hud_qa.hpp"

namespace eh=ps2::at1_encounter_hud;
namespace hud=::at1::authored_hud;
namespace win=::at1::window_ui;
namespace {
eh::Atlas atlas;
win::Packet packet;
unsigned attempts=0, stages=0;
bool reject=false;
std::uint64_t source_frame=0;
constexpr std::uint64_t epoch=91;
constexpr ::at1::ui_coordinates::DisplayMetrics display{1280,720,1919,1079,8};
::at1::ui_canvas::Hud composed;

bool accept(const win::Canvas &c) {
    ++attempts;
    if (reject) return false;
    check(c.layer==win::Layer::hud && c.frame==source_frame && c.owner_epoch==epoch,"HUD source ticket");
    check(win::encode(c,packet),"real window draw encoder refused");
    ++stages;
    return true;
}

bool merged(const win::Canvas &c) { return ::at1::hud_canvas::prepend_authored(composed,c,accept); }

void other_hud(std::uint32_t pixel) {
    namespace tags=::at1::hud_packets;
    tags::Vertex proof{};
    proof.family=tags::Family::dialogue_advance;proof.owner=42;proof.frame=source_frame;
    proof.epoch=epoch;proof.display=display;
    win::ImageQuad image;
    image.bounds={3,4,5,6};image.width=image.height=1;image.pixels={pixel};
    check(::at1::hud_canvas::append(composed,{proof,proof},win::space(),image,accept),"other HUD could not append");
}

std::vector<std::uint8_t> file(const char *name) {
    std::ifstream input(name,std::ios::binary);
    return {(std::istreambuf_iterator<char>(input)),{}};
}

unsigned channel(std::uint32_t word,unsigned shift) {return (word>>shift)&255u;}
void compare_with_retail(const SpritePacket &p,const win::Draw &q,hud::Bytes rgba,
                         const std::vector<std::uint32_t> &raster) {
    check(p[2]==342 && p[3]==kTex0 && !(p[6]>>32) && !(p[8]>>32),"retail type-0 modulated sprite");
    const auto pos=[](std::uint64_t word) {
        return std::array{int(word&65535u)/16-1728,int((word>>16)&65535u)/16-1824};
    };
    const auto uv=[](std::uint64_t word) {
        check((word&15)==8 && ((word>>16)&15)==8,"retail half-texel phase");
        return std::array{unsigned(word&65535u)/16,unsigned((word>>16)&65535u)/16};
    };
    const auto a=pos(p[6]), b=pos(p[8]);
    const auto s=uv(p[5]), t=uv(p[7]);
    const unsigned w=t[0]-s[0],h=t[1]-s[1];
    check(w==unsigned(b[0]-a[0]) && h==unsigned(b[1]-a[1]),"retail unit axes");
    const auto &space=packet.space;
    const auto x=[&](int v){return float(space.width-(640-v)*2.25);};
    const auto y=[](int v){return float(double(v)*1080/448);};
    check(q.left==x(a[0]) && q.right==x(b[0]) && q.top==y(a[1]) && q.bottom==y(b[1]),"native source quad/anchor drift");
    check(q.side==(0xc0000000u|w) && q.reserved==h && q.rgba==0xffffffffu && q.u0==0 && q.v0==0 &&
          q.u1==float(w) && q.v1==float(h),"atlas cell/point phase drift at an abutting atlas edge");
    check(q.offset+w*h<=raster.size(),"encoded window atlas span");
    const auto tint=std::uint32_t(p[4]);
    for (unsigned j=0;j<h;++j) for (unsigned i=0;i<w;++i) {
        const auto *t=rgba.data()+4*((s[1]+j)*256+s[0]+i);
        const auto got=raster[q.offset+j*w+i];
        for (unsigned k=0;k<3;++k)
            check(channel(got,8*k)==std::min(255u,t[k]*channel(tint,8*k)/128u),"retail decoded RGB/tint drift");
        const unsigned a=t[3]*channel(tint,24)/128u;
        check(channel(got,24)==(255*a+64)/128u,"retail decoded CLUT/tint alpha drift");
    }
}
}

bool hud_before_call(const Cpu &c) {
    const auto space=win::space();
    const auto before=c;
    std::array<std::uint8_t,256> output;
    std::memcpy(output.data(),g_ram+kBuffer,output.size());
    const auto cursor=ld32(kContext), usage=ld32(kContext+48), depth=ld32(0xa7a798), inherited=ld32(0xa7a778);
    check(cursor==kBuffer && usage==0,"native ingress did not run before GIF list entry");
    const auto prev=attempts;
    check(!eh::stage_before_call(c,{},space,source_frame,epoch) && attempts==prev,"unowned atlas submitted");
    check(!eh::stage_before_call(c,atlas,space,source_frame,0) && attempts==prev,"missing owner epoch submitted");
    auto stale=space;--stale.display.revision;
    check(!eh::stage_before_call(c,atlas,stale,source_frame,epoch) && attempts==prev,"stale display submitted");
    const auto test_word=[&](unsigned address,unsigned replacement) {
        const auto value=ld32(address);
        st32(address,replacement);
        check(!eh::stage_before_call(c,atlas,space,source_frame,epoch) && attempts==prev,"unbound source state submitted");
        st32(address,value);
    };
    test_word(0x1cae50,0);
    test_word(0xa7a798,1);
    test_word(kList,at1_encounter_gauge::kFillSprite);
    test_word(kList+96+8,1); // later descriptor: no submit of an earlier prefix
    test_word(0x415c38+4,0x00ff000du); // unsupported sampling phase on a scaled axis
    // Shift both V endpoints by one: still a unit axis and inside the full
    // image, but now leaks across the backing cell into the frame's row.
    constexpr unsigned backing=0x415c4c;
    const auto v0=ld16(backing+4), v1=ld16(backing+8);
    st16(backing+4,v0+1);st16(backing+8,v1+1);
    check(!eh::stage_before_call(c,atlas,space,source_frame,epoch) && attempts==prev,"borrowed neighbor row across seam");
    st16(backing+4,v0);st16(backing+8,v1);
    const bool supported=std::bit_cast<std::int32_t>(ld32(0xc265dc))>=0;
    // The old writer's relocated TEX0 is deliberately unavailable to the
    // adapter. Restore it only for the separate retail compatibility oracle.
    const auto tex0=ld64(kTexture+32);
    st64(kTexture+32,0);
    const bool staged=eh::stage_before_call(c,atlas,space,source_frame,epoch);
    check(staged==(supported && !reject),"native group admission");
    st64(kTexture+32,tex0);
    check(attempts==prev+unsigned(supported),"submitted a group prefix or retried admission");
    check(!std::memcmp(&c,&before,sizeof c) && !std::memcmp(output.data(),g_ram+kBuffer,output.size()) &&
          cursor==ld32(kContext) && usage==ld32(kContext+48) && depth==ld32(0xa7a798) && inherited==ld32(0xa7a778),
          "source consumer changed CPU/context or wrote a GIF packet");
    return staged;
}

int main(int argc,char **argv) { try {
    check(argc==7,"expected retail ELF, layout, independent atlas, packet output and aspect");
    const bool classic=std::string_view(argv[6])=="4:3";
    check(classic || std::string_view(argv[6])=="16:9","unknown aspect fixture");
    using ::at1::encounter_hud_qa::Range;
    check(Range::parse("8000:8119").contains(8119) &&
          !Range::parse("8000:8120").contains(8000) && !Range::parse("8000:7999").contains(8000) &&
          !Range::parse("8000:8010x").contains(8000),"QA escaped the selected frame bound");
    const auto elf=file(argv[1]), rgba=file(argv[3]);
    check(elf.size()==9974324 && rgba.size()==256*128*4,"retail fixture inputs");
    std::memcpy(g_ram+0x100000,elf.data()+0x1000,9938616);
    ps2::at1::data::Layout layout;
    std::string error;
    check(layout.open(argv[2],error),error.c_str());
    atlas=eh::Atlas::load(layout);
    check(bool(atlas.image()),"retail installed AT_ENCOUNT atlas not loaded");
    auto tim2=file(argv[4]);
    check(bool(eh::Atlas::from_tim2(tim2).image()),"same owned TIM2 rejected");
    tim2[64]^=1;
    check(!eh::Atlas::from_tim2(tim2).image(),"same-size but unauthenticated texture accepted");
    win::publish_display(display);
    win::install(accept);
    const std::array cases{DrawInput{0,1},DrawInput{1,65},DrawInput{61,67},DrawInput{100,99},
                           DrawInput{61,71,true,false,64},DrawInput{1,50,true,true},
                           DrawInput{61,1,false},DrawInput{70,76,true,true,-127}};
    for (const auto in:cases) {
        ++source_frame;
        const auto prev=stages;
        auto original=draw(elf,in,Route::retail,retail_unit_0032);
        GuestDraw after;
        const auto unchanged=draw(elf,in,Route::retail,unit_0032,&after);
        compare(original,unchanged);
        const bool accepted=in.visible && in.alpha_scale>=0;
        check(stages==prev+unsigned(accepted),"native route/visibility admission");
        if (!accepted) continue;
        check(packet.draws.size()==original.size(),"window draw order/count differs from author");
        for (unsigned i=0;i<packet.draws.size();++i) {
            if (i) check(packet.draws[i].offset>packet.draws[i-1].offset,"window draw order changed");
            compare_with_retail(original[i],packet.draws[i],rgba,packet.atlas.flatten());
        }
        check(packet.draws.back().right==float(packet.space.width),"frame no longer anchored at the right edge");
    }
    reject=true;
    const auto prev=stages;
    ++source_frame;
    compare(draw(elf,{61},Route::retail,retail_unit_0032),draw(elf,{61},Route::retail,unit_0032));
    check(stages==prev,"failed window submission published a group");
    reject=false;
    live_integration=true;
    namespace tags=::at1::hud_packets;
    tags::epoch.store(epoch);
    tags::frame_provider=+[](){return source_frame;};
    tags::enabled=true;
    auto &patch=session();
    if(classic) {
        check(!patch.bind_encounter_cold_boot(elf,error),"classic bound without installed reader");
        eh::bind_installed(atlas);
        auto foreign=elf;foreign.back()^=1;
        check(!patch.bind_encounter_cold_boot(foreign,error),"classic bound wrong full ELF");
        const auto delay=ld32(0x1cae54);
        st32(0x1cae54,0);
        check(!patch.bind_encounter_cold_boot(elf,error),"classic bound changed original RAM");
        st32(0x1cae54,delay);
        // A wide-only witness is neither read nor required by this bind.
        const auto projection=ld32(kProjection3dObservationPc);
        st32(kProjection3dObservationPc,0);
        check(patch.bind_encounter_cold_boot(elf,error),error.c_str());
        st32(kProjection3dObservationPc,projection);
        check(!patch.enabled(),"encounter binding enabled Hor+");
    } else {
        eh::bind_installed(atlas);
        check(patch.bind_cold_boot(elf,error),error.c_str());
    }
    win::install(merged);
    std::ofstream streams(argv[5],std::ios::binary);
    for(unsigned fill:{0u,61u}) {
        ++source_frame;
        // Classic boot uses the real HUD source frame, without asking the
        // widescreen frame/aspect owner to begin or rewrite the projection.
        if(!classic) check(patch.begin_frame(source_frame),"actual field source frame");
        other_hud(0xff113355u);
        GuestDraw control, native;
        const auto original=draw(elf,{fill},Route::retail,retail_unit_0032,&control,nullptr,true);
        const auto original_stamp=ld32(0xc26120+8),original_counter=ld32(kWidget-17172);
        check(original_stamp && original_counter==7+2*original.size(),"retail texture age pass did not execute");
        const auto overlay_only=stages;
        if(classic) {
            tags::enabled=false;
            compare(original,draw(elf,{fill},Route::retail,unit_0032,nullptr,nullptr,true));
            tags::enabled=true;
            patch.movie_packet();
            compare(original,draw(elf,{fill},Route::retail,unit_0032,nullptr,nullptr,true));
            check(patch.take_movie_packet(),"classic movie source not observed");
            check(stages==overlay_only,"classic admitted with HUD transport disabled or a movie source");
        }
        rewrite_before_finish=true;
        compare(original,draw(elf,{fill},Route::retail,unit_0032,nullptr,nullptr,true));
        rewrite_before_finish=false;
        check(stages==overlay_only && packet.draws.size()==1,"same-byte late rewrite retired a prefix");
        const auto packet_size=original.size()*sizeof(SpritePacket);
        const auto fallback=tags::seal(0,{g_spr,packet_size});
        check(tags::accept(fallback,packet_size) && fallback.count==2*original.size(),
              "whole-packet rewrite lost an unchanged fallback XYZ lane");
        for(unsigned i=0;i<fallback.count;++i)
            check(fallback.vertices[i].family==tags::Family::encounter,
                  "refused group promoted an encounter fallback");
        reject=true;
        compare(original,draw(elf,{fill},Route::retail,unit_0032,nullptr,nullptr,true));
        reject=false;
        check(stages==overlay_only && packet.draws.size()==1,"rejected merge dropped the overlay or original");
        const auto before=patch.native_encounter_packet_tails();
        auto retained=draw(elf,{fill},Route::retail,unit_0032,&native,nullptr,true);
        control.compare_to(native);
        check(ld32(0xc26120+8)==original_stamp && ld32(kWidget-17172)==original_counter,
              "native handoff removed a texture-use side effect");
        check(retained.size()==original.size() && patch.native_encounter_packet_tails()-before==original.size() &&
              packet.draws.size()==original.size()+1 && packet.encounter_base_draws==original.size(),
              "live list completion did not stage the exact base prefix");
        for(unsigned i=0;i<original.size();++i) {
            check(retained[i][1]==0xfd353160u,"production producer did not retire XYZ2");
            compare_with_retail(original[i],packet.draws[i],rgba,packet.atlas.flatten());
        }
        const auto claims=tags::seal(0,{g_spr,retained.size()*sizeof(SpritePacket)});
        check(tags::accept(claims,retained.size()*sizeof(SpritePacket)) && claims.count==2*retained.size(),
              "producer did not stamp both live retirement endpoints");
        for(unsigned i=0;i<claims.count;++i)
            check(claims.vertices[i].family==tags::Family::encounter_retired && claims.vertices[i].reserved==1+i/2,
                  "retirement stamps were not owned draws in source order");
        // Later prompt stays above the base and the preceding prompt, and an
        // already-accepted prefix survives a second invocation/refusal.
        other_hud(0xff7799bbu);
        check(packet.atlas[packet.draws[original.size()].offset]==0xff113355u &&
              packet.atlas[packet.draws[original.size()+1].offset]==0xff7799bbu,"unrelated HUD was replaced or reordered");
        const auto staged=stages;
        compare(original,draw(elf,{fill},Route::retail,unit_0032,nullptr,nullptr,true));
        check(stages==staged && packet.draws.size()==original.size()+2,"duplicate overwrote the source HUD");
        std::uint32_t n=unsigned(original.size());
        streams.write(reinterpret_cast<const char *>(&n),sizeof n);
        streams.write(reinterpret_cast<const char *>(original.data()),n*sizeof(SpritePacket));
        streams.write(reinterpret_cast<const char *>(retained.data()),n*sizeof(SpritePacket));
        streams.write(reinterpret_cast<const char *>(claims.vertices.data()),claims.count*sizeof(tags::Vertex));
        for(unsigned i=0;i<n;++i)retained[i][1]=original[i][1];
        compare(original,retained);
        if(!classic) patch.finish_frame(source_frame);
    }
    if(classic) {
        const Cpu projection{};
        patch.observe_projection_3d(projection);
        patch.observe_projection_2d(projection);
        constexpr std::uint64_t xyz=0x123456789abcde00ull;
        check(!patch.enabled() && !patch.begin_frame(++source_frame) &&
              patch.finish_frame(source_frame).aspect==DisplayAspect::unchanged &&
              patch.text_xyz(xyz)==xyz && !patch.observation_3d_hits() && !patch.observation_2d_hits(),
              "classic encounter changed projection, source aspect or unrelated UI packing");
    }
    check(bool(streams),"retained original/production packet fixture write");
    std::cout<<"PASS "<<argv[6]<<" installed AT_ENCOUNT type-0 geometry, owned TIM2 material, point phase and ordered native window draws; live producer retained non-raster writes\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;} }
