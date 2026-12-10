// Production safe-area callback + exact original layout/list/kind3 XYZ/UV.
// No window/game/GS. The optional GDI lane only measures the bundled private font.
#include "generated_mirror_base.hpp"
#include "generated_mirror_slices.hpp"
constexpr unsigned Q=0x1d00000,BUF=0x1d01000;
Bytes last_packet;
unsigned hook_calls{},negative_cases{};
bool probe_negatives{};

void emit_mirror_frame(Cpu &source){
    st32(Q,BUF);st32(Q+48,0);
    Cpu c=source;c.r[4].w[0]=Q;c.budget=1000000;
    const auto ret=c.r[31].w[0],sp=c.r[29].w[0];
    mirror_0006(c,77,0); // Original 119060 -> 1163b0 -> 116588 -> kind3.
    check(c.pc==ret&&c.r[29].w[0]==sp,"mirror packet continuation/stack");
    check(ld32(Q)==BUF+80,"exactly one actual mirrored tail packet");
    check(ld32(0xa7a784)==0,"kind3 horizontal flip state was not restored");
    last_packet.assign(g_ram+BUF,g_ram+BUF+80);
}

bool mirror_hook(Cpu &c,unsigned pc){
    ++hook_calls;
    if(probe_negatives){
        probe_negatives=false;
        auto byte=[&](unsigned at,unsigned v){auto prior=ld8(at);st8(at,v);nochange(c,pc);st8(at,prior);++negative_cases;};
        auto half=[&](unsigned at,unsigned v){auto prior=ld16(at);st16(at,v);nochange(c,pc);st16(at,prior);++negative_cases;};
        auto word=[&](unsigned at,unsigned v){auto prior=ld32(at);st32(at,v);nochange(c,pc);st32(at,prior);++negative_cases;};
        byte(S+18,1); // Different body style remains unsupported.
        half(S+28,99);
        half(P+8*48+8,0); // Extra text-label record is not included by this fitter.
        word(c.r[29].w[0]+120,0x13e868); // Foreign caller, despite same frame.
        word(T,0); // Unpublished slot cannot acquire presentation ownership.
        word(0x56e288,0x3f400000); // kind3 scaled X, not a positive-size UV flip.
        word(0x56e28c,0x3fc00000);
        word(0xa7a78c,0x3e800000); // Rotation changes the actual quad.
        const unsigned rec=P+(ld8(S+40)==4?6:4)*48;
        word(rec+16,1); // Other flip/state flags are not the certified shape.
        auto mode=config.mode;config.mode=Mode::observe_only;nochange(c,pc);config.mode=mode;++negative_cases;
    }
    return text_event(c,pc);
}
struct Evidence {Frame frame;Bytes packet,records;std::array<int,4> quad;int tw,th;};
Evidence captured(unsigned name,unsigned tail,int x,int y,bool enabled){
    auto f=draw(13,name,tail,x,y,enabled);
    check(ld32(0x968110+3*4)==0x116710,"original kind3 table target");
    const unsigned rec=P+(tail==4?6:4)*48;
    check(ld16(rec+8)==0&&ld16(rec+12)==3&&ld32(rec+16)==0,"native mirrored record not selected");
    auto q=last_packet;
    auto xy=[&](unsigned off,int base){return int(q[off]|unsigned(q[off+1])<<8)/16-base;};
    std::array<int,4> quad{xy(48,1728),xy(50,1824),xy(64,1728),xy(66,1824)};
    const int rx=f.x+std::int16_t(ld16(rec+4)),ry=f.y+std::int16_t(ld16(rec+6));
    auto res=ld32(rec);
    check(quad==std::array<int,4>{rx,ry,rx+int(ld16(res+10)),ry+int(ld16(res+12))},"kind3 quad is not root + child offset + unchanged dimensions");
    // Flip reverses horizontal UV, not XY extents; Y UV direction is unchanged.
    auto uv=[&](unsigned at){return unsigned(q[at]|unsigned(q[at+1])<<8);};
    check(uv(40)>uv(56)&&uv(42)<uv(58),"kind3 did not preserve actual horizontal UV mirror");
    return {f,q,Bytes(g_ram+P,g_ram+P+9*48),quad,int(ld16(T+170))/16,int(ld16(T+172))/16};
}
bool inside(const Evidence &e,unsigned name){
    auto f=e.frame;
    int l=std::min(f.x,e.quad[0]),t=std::min(f.y,e.quad[1]);
    int r=std::max(f.x+f.w,e.quad[2]),b=std::max(f.y+f.h,e.quad[3]);
    if(name){l=std::min(l,f.x+5);r=std::max(r,f.x+std::max(f.w-2,137));}
    return l>=8&&r<=632&&t>=8&&b<=440&&f.tx>=f.x&&f.ty>=f.y&&f.tx+e.tw<=f.x+f.w&&f.ty+e.th<=f.y+f.h;
}
void json_evidence(std::ostream &out,const Evidence &e){auto f=e.frame;
    out<<"{\"root\":["<<f.x<<','<<f.y<<"],\"size\":["<<f.w<<','<<f.h<<"],\"text\":["<<f.tx<<','<<f.ty
       <<"],\"text_size\":["<<e.tw<<','<<e.th<<"],\"quad\":["<<e.quad[0]<<','<<e.quad[1]<<','<<e.quad[2]<<','<<e.quad[3]<<"]}";
}
int main(int argc,char **argv){try{
    check(argc==3||argc==4,"ELF ROWS_JSON [bundled Mplus TTF]");
    auto elf=read_file(std::filesystem::u8path(argv[1]),16<<20);load_elf(elf);
    config={};config.mode=Mode::present;config.proportional=config.virtual_ascii=true;config.guest_blob=0xe00000;config.targets.emplace_back();
    config.font=Bytes(elf.begin()+0x545ef0,elf.begin()+0x545ef0+4558);
    for(auto &m:config.metrics)m={10,11};config.metrics[kEllipsisIndex]={20,19};config.metrics[66]={5,0};config.blank={5,0};
    if(argc==4){NativeFontConfig font{std::filesystem::u8path(argv[3]),"Rounded Mplus 1c Medium",500,20,19};font.proportional=true;
        for(int i=0;i<kGlyphCount;++i){std::string why;check(rasterize_translated_glyph(glyph_scalar(i),font,config.tiles[i],why,&config.metrics[i]),why.c_str());}}
    // Controlled native draw state: unit scale, no rotation, valid packet queue;
    // texture/cache binding is stubbed, not a claim about loaded retail pixels.
    st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0xa7a78c,0);
    unsigned cases=0,fitted=0,red=0;
    std::ofstream rows(std::filesystem::u8path(argv[2]));rows<<"[";
    for(auto body:{U"Тогда приказы госпожи Шурелии должны определять твои действия. В этом твой долг.",
                   U"Тогда приказы госпожи\u2028Шурелии\u2028должны определять твои\u2028действия.\u2028В этом твой долг."}){
        prepare(lowered(body));check(ld16(T+48)>=3,"long mirrored fixture not multiline");
        for(unsigned name:{0u,17u})for(unsigned tail:{4u,6u})for(auto xy:{std::pair{600,420},std::pair{-40,-20},std::pair{160,420},std::pair{160,80}}){
            const auto a=captured(name,tail,xy.first,xy.second,false);
            probe_negatives=cases==0;
            const auto b=captured(name,tail,xy.first,xy.second,true);
            const int dx=b.frame.x-a.frame.x,dy=b.frame.y-a.frame.y;
            check(a.frame.w==b.frame.w&&a.frame.h==b.frame.h&&a.tw==b.tw&&a.th==b.th&&a.records==b.records,"whole-balloon repair changed body/header/tail resources or text metrics");
            check(b.frame.tx-a.frame.tx==dx&&b.frame.ty-a.frame.ty==dy,"text origin detached from root translation");
            auto expected=a.packet;
            for(unsigned off:{48u,64u})for(auto axis:{std::pair{0u,dx},std::pair{2u,dy}}){
                auto p=off+axis.first;auto v=int(expected[p]|unsigned(expected[p+1])<<8)+16*axis.second;
                expected[p]=v&255;expected[p+1]=(v>>8)&255;
            }
            check(expected==b.packet,"mirrored packet changed beyond shared root XY translation (UV/colour/tag/Z drift)");
            red+=!inside(a,name);fitted+=inside(b,name);
            rows<<(cases?",\n":"")<<"{\"tail\":"<<tail<<",\"name\":"<<name<<",\"anchor\":["<<xy.first<<','<<xy.second<<"],\"before\":";
            json_evidence(rows,a);rows<<",\"after\":";json_evidence(rows,b);rows<<'}';++cases;
        }
    }
    rows<<"]\n";rows.close();
    prepare(lowered(U"Да!"));
    for(unsigned tail:{4u,6u}){auto a=captured(17,tail,200,200,false),b=captured(17,tail,200,200,true);
        check(inside(a,17)&&a.packet==b.packet&&!std::memcmp(&a.frame,&b.frame,sizeof(Frame)),"fitting mirrored balloon changed");}
    std::cout<<"mirrored cases="<<cases<<" inside_after="<<fitted<<" overflowing_original="<<red<<" unsupported_unchanged="<<negative_cases<<" actual_GDI="<<(argc==4)<<"\n";
    check(red>0,"missing native overflow RED control");check(fitted==cases,"mirrored whole composition still outside safe area");
    check(negative_cases==10&&hook_calls==cases*2+4,"missing native hook or unsupported boundary");
    // Drive the real 1401e0 group-open through the same original chrome
    // roster. The frame and emitted packet stay in the canonical chart.
    namespace scene=::at1::dialogue_scene;
    scene::source_now.store(+[]()->std::uint64_t { return 9; });
    scene::enqueue.store(+[](scene::Edge,const scene::Ticket &) { return true; });
    st64(STACK+64,0x13e9c0);
    for (auto size : {std::pair{1280,960},std::pair{1280,720},std::pair{1680,720},std::pair{1280,800}}) {
        const auto scale=::at1::camera::x_scale({size.first,size.second});
        ::at1::camera::publish_x_scale(scale);
        for (unsigned tail : {4u,6u}) for (int x : {-200,830}) {
            const auto a=captured(17,tail,x,200,true);
            const auto &open=scene::producer::open;
            if (scale==1.f) {
                check(!open.ticket.serial,"old 4:3 frame minted a side ticket");
                continue;
            }
            check(open.ticket.serial && open.ticket.slot==S && open.stack==STACK &&
                  open.draw_context==0x1700000 && open.body==scene::Edge::cancel,
                  "actual AOT chrome did not open its exact scene-only scope");
            const auto &placement=open.ticket.placement;
            const auto dx=placement.shift(scale).value_or(0);
            check(a.frame.x==placement.fallback_x && dx*x>0 && inside(a,17) &&
                  placement.baseline.left<=a.quad[0] && placement.baseline.right>=a.quad[2] &&
                  placement.baseline.top<=a.quad[1] && placement.baseline.bottom>=a.quad[3],
                  "AOT chrome/packet lost canonical placement");
            const auto left=::at1::camera::project_x(placement.baseline.left+dx,640,scale);
            const auto right=::at1::camera::project_x(placement.baseline.right+dx,640,scale);
            check(left>=0 && right<=640 && (x<0 ? placement.baseline.left+dx<0 : placement.baseline.right+dx>640),
                  "AOT group did not use the enlarged chart");
            scene::leave(STACK,0,0,false);
        }
    }
    std::cout<<"PASS mirrored native layout/root/text + original kind3 list/UV/XYZ packets; no game/window/GPU\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
