// No window/game/GPU. Original AOT measure/extent/layout consumers are supplied
// by the Python runner from exact private units transformed by the real tool.
#define main prior_text_contract_main
#include "native_text_overlay_test.cpp"
#undef main
#include "ps2/generated.hpp"
#ifdef _WIN32
#include <windows.h>
#endif
namespace ps2 {
void breakpoint(Cpu&,std::uint32_t){throw std::runtime_error("breakpoint");}
void bad_entry(Cpu&,std::uint32_t){throw std::runtime_error("bad entry");}
std::uint32_t mfc0(Cpu&,std::uint32_t,std::uint32_t){throw std::runtime_error("unselected allocator mfc0");}
void set_interrupts(Cpu&,bool){throw std::runtime_error("unselected allocator interrupts");}
}
#include "generated_text_slices.hpp"
namespace ps2 {
void dispatch(Cpu &c,std::uint32_t,std::uint32_t depth){sliced_dispatch(c,depth);}
void call(Cpu &c,std::uint32_t pc,std::uint32_t depth){c.pc=pc;sliced_dispatch(c,depth);}
}
struct Frame {int x{},y{},w{},h{},tx{},ty{};std::array<int,5> tail{};} frame;
#include "generated_balloon_slices.hpp"
constexpr unsigned T=0xc3fbd8,S=T-64,STR=0xe10000,STACK=0x17f0000,P=0x4177b0;
void invoke(Cpu &c,unsigned pc){c.pc=pc;c.r[31].sd[0]=0xdeadbeec;c.r[29].sd[0]=STACK;c.budget=1000000;
    for(unsigned n=0;c.pc!=0xdeadbeec;++n){check(n<10000,"native loop");sliced_dispatch(c,0);}}
void load_elf(const Bytes &elf){check(supports_elf(elf),"exact ELF required");
    for(unsigned off=52,n=0;n<unsigned(elf[44]|elf[45]<<8);++n,off+=32)if(word(elf,off)==1){
        auto pos=word(elf,off+4),va=word(elf,off+8),size=word(elf,off+16);std::copy_n(elf.begin()+pos,size,g_ram+va);}}
Bytes lowered(std::u32string_view input){Bytes out;for(auto ch:input){if(ch==U'\u2028'){out.insert(out.end(),{'C','R'});continue;}auto pair=translated_glyph_cp932(ch);check(pair!=0,"test scalar mapping");out.insert(out.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});}out.push_back(0);return out;}
Slot prepare(const Bytes &b,unsigned name=0,unsigned tail=0,unsigned columns=13){std::memset(g_ram+S,0,480);st16(S,1);st16(S+28,100);st16(S+42,name);st8(S+40,tail);
    st16(T+22,352);st16(T+24,352);st16(T+28,32);st16(T+174,100);st16(T+176,100);st8(T+30,columns);
    Target target;target.replacement=b;auto plan=plan_layout(target,T);
    plan.pointer=STR;plan.generation=1;slots[0]=plan;std::copy(plan.layout.begin(),plan.layout.end(),g_ram+STR);st32(T,STR);st8(T+30,255);
    Cpu c{};c.r[28].sd[0]=0xa7ea70;c.r[4].sd[0]=T;invoke(c,0x132af0);
    check(ld16(T+48)>0&&ld16(T+170)>0,"actual native measure");return plan;}
Frame draw(unsigned mode,unsigned name,unsigned tail,int x,int y,bool enabled){
    st8(S+16,mode);st8(S+18,0);st8(S+19,0);st16(S+28,100);st8(S+40,tail);st16(S+42,name);
    st32(S+20,x);st32(S+24,y);st32(S+48,0);st32(S+52,0);
    st16(P+8*48+8,0xffff);
    Cpu c{};c.r[28].sd[0]=0xa7ea70;c.r[29].sd[0]=STACK;c.r[31].sd[0]=0x13e864;c.budget=1000000;
    c.r[4].sd[0]=0x1700000;c.r[5].sd[0]=S+16;c.r[6].sd[0]=STACK+32;c.r[7].sd[0]=0;
    c.r[8].sd[0]=STACK;c.r[9].sd[0]=STACK+16;
    // The real extent consumer feeds the same dimensions as dialogue draw.
    Cpu extent{};extent.r[4].sd[0]=T;extent.r[5].sd[0]=STACK+256;extent.r[6].sd[0]=STACK+260;
    extent.r[31].sd[0]=0xdeadbeec;extent.r[29].sd[0]=STACK+300;extent.budget=1000000;
    native_extent(extent,0,0);check(extent.pc==0xdeadbeec,"extent continuation");
    st32(STACK,ld32(STACK+256));st32(STACK+4,ld32(STACK+260));
    st32(STACK+16,ld32(STACK+256));st32(STACK+20,ld32(STACK+260));
    config.mode=enabled?Mode::present:Mode::observe_only;
    native_balloon_f(c,387,0);check(c.pc==0x13e864&&c.r[29].w[0]==STACK,"native balloon continuation/stack");return frame;
}
void visible(const Frame &f){
    int l=f.x,r=f.x+f.w,t=f.y,b=f.y+f.h;
    // Independent expected extents of the original enabled sprite records.
    for(unsigned i=3;i<=7;++i)if(std::int16_t(ld16(P+i*48+8))>=0){
        auto rec=P+i*48,res=ld32(rec);int x=f.x+std::int16_t(ld16(rec+4)),y=f.y+std::int16_t(ld16(rec+6));
        l=std::min(l,x);r=std::max(r,x+int(ld16(res+10)));t=std::min(t,y);b=std::max(b,y+int(ld16(res+12)));
    }
    if(ld16(S+42)){l=std::min(l,f.x+21);r=std::max(r,f.x+21+116);}
    check(l>=8&&r<=632&&t>=8&&b<=440,"actual native body/header/tail outside safe area");
    check(f.tx>=f.x&&f.tx+int(ld16(T+170)/16)<=f.x+f.w&&f.ty>=f.y&&f.ty+int(ld16(T+172)/16)<=f.y+f.h,"entire text extent outside body");
    // Fitted, aspect-preserving 4:3 native presentation at the requested sizes.
    // Bigger output does not alter any guest layout or repair an off-screen box.
    for(auto size:{std::pair{1920,1080},std::pair{1280,800}}){
        const double vw=std::min(double(size.first),double(size.second)*4/3),vh=vw*3/4;
        const double ox=(size.first-vw)/2,oy=(size.second-vh)/2;
        check(ox+l*vw/640>=0&&ox+r*vw/640<=size.first&&oy+t*vh/448>=0&&oy+b*vh/448<=size.second,"fitted viewport clip");
    }
}
#ifdef _WIN32
void ellipsis_gdi(const NativeFontConfig &font){
    auto dc=CreateCompatibleDC(nullptr);auto f=CreateFontW(-font.em,0,0,0,font.weight,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_TT_ONLY_PRECIS,CLIP_DEFAULT_PRECIS,ANTIALIASED_QUALITY,DEFAULT_PITCH,L"Rounded Mplus 1c Medium");auto old=SelectObject(dc,f);
    MAT2 mat{{0,1},{0,0},{0,0},{0,1}};GLYPHMETRICS gm{},dot{};
    check(GetGlyphOutlineW(dc,0x2026,GGO_METRICS,&gm,0,nullptr,&mat)!=GDI_ERROR&&GetGlyphOutlineW(dc,L'.',GGO_METRICS,&dot,0,nullptr,&mat)!=GDI_ERROR,"independent GDI metrics");
    const auto &tile=config.tiles[kEllipsisIndex];const auto &metric=config.metrics[kEllipsisIndex];
    int low=24,high=-1,groups=0;bool prior=false;
    for(int x=0;x<24;++x){bool ink=false;for(int y=0;y<24;++y)if((tile[y*12+x/2]>>((x%2)*4))&15){low=std::min(low,y);high=std::max(high,y);ink=true;}if(ink&&!prior)++groups;prior=ink;}
    check(metric.advance==gm.gmCellIncX&&metric.ink_right==gm.gmptGlyphOrigin.x+int(gm.gmBlackBoxX)+1,"ellipsis lost actual GDI advance/bearing");
    check(groups==3&&low>=font.baseline-5&&high==font.baseline-int(dot.gmptGlyphOrigin.y)+int(dot.gmBlackBoxY)-1,"ellipsis not at period baseline");
    check(low>font.baseline-gm.gmptGlyphOrigin.y,"midline ellipsis was not moved");
    std::cout<<"actual GDI ellipsis advance="<<metric.advance<<" ink_y="<<low<<".."<<high<<" original_midline_y="<<font.baseline-gm.gmptGlyphOrigin.y<<"\n";
    SelectObject(dc,old);DeleteObject(f);DeleteDC(dc);
}
#endif
int main(int argc,char **argv){try{
    check(argc==2||argc==3,"ELF [bundled Mplus TTF]");auto elf=read_file(std::filesystem::u8path(argv[1]),16<<20);load_elf(elf);
    config={};config.mode=Mode::present;config.proportional=config.virtual_ascii=true;config.guest_blob=0xe00000;config.targets.emplace_back();
    config.font=Bytes(elf.begin()+0x545ef0,elf.begin()+0x545ef0+4558);
    for(auto &m:config.metrics)m={10,11};config.metrics[kEllipsisIndex]={20,19};config.metrics[66]={5,0};config.blank={5,0};
    if(argc==3){NativeFontConfig font{std::filesystem::u8path(argv[2]),"Rounded Mplus 1c Medium",500,20,19};font.proportional=true;
        for(int i=0;i<kGlyphCount;++i){std::string why;check(rasterize_translated_glyph(glyph_scalar(i),font,config.tiles[i],why,&config.metrics[i]),why.c_str());}
#ifdef _WIN32
        ellipsis_gdi(font);
#endif
    }
    check(translated_glyph_cp932(U'…')==0xf0a0&&translated_glyph_scalar(0xf0a0)==U'…'&&!translated_glyph_scalar(0x8163)&&!translated_ascii_cp932(U'…'),"additive wire domain");
    for(auto text:{U"…Что это… Что здесь происходит?!",U"Да… нет…",U"…",U"… …"}){
        auto plan=prepare(lowered(text));unsigned glyphs=0;for(auto ch:std::u32string_view(text)){(void)ch;++glyphs;}
        Cpu c{};c.r[4].sd[0]=STR;invoke(c,0x1326a0);check(c.r[2].w[0]==glyphs,"ellipsis native glyph count");
        c.r[4].sd[0]=T;invoke(c,0x132510);check(ld8(T+31)==glyphs,"ellipsis fast-forward");
        c.r[4].sd[0]=T;invoke(c,0x132584);check(c.r[2].w[0]!=0,"ellipsis completion");
        unsigned offset=0;for(auto ch:std::u32string_view(text)){
            if(ch==U'…'){auto at=std::find(plan.offsets.begin(),plan.offsets.end(),offset);const auto advance=unsigned(config.metrics[kEllipsisIndex].advance*352/24);
                check(at!=plan.offsets.end()&&plan.advances[at-plan.offsets.begin()]==advance,"start/middle ellipsis native advance");
                // Execute the actual post-glyph draw continuation and its real
                // transformed metric seam, not a direct call to the callback.
                constexpr unsigned context=0xe20000;std::memset(g_ram+context,0,80);
                st32(context+36,STR+offset);st32(context+16,17);st16(context+60,100);
                Cpu draw{};draw.r[16].w[0]=context;draw.r[17].w[0]=T;draw.r[29].w[0]=STACK-32;draw.budget=1000000;
                st64(STACK-32,context);st64(STACK-24,T);st64(STACK-16,0xdeadbeec);
                native_draw_advance(draw);check(draw.pc==0xdeadbeec&&draw.r[29].w[0]==STACK&&ld32(context+16)==17+advance,"draw/measure ellipsis pen disagreement");
            }
            offset+=2;
        }
    }
    // Actual leaf upload stays private-keyed. All original2279 incl8163 inert.
    Cpu c{};baseline(c);st8(0x170000,0xf0);st8(0x170001,0xa0);c.r[4].w[0]=0x170000;c.r[5].w[0]=20;
    check(text_event(c,0x131440)&&ld8(kDirty)==1,"private ellipsis cache fill");
    auto dst=kCache+0x100+20*12;for(unsigned y=0;y<24;++y)for(unsigned x=0;x<12;++x)check(ld8(dst+y*256+x)==config.tiles[kEllipsisIndex][y*12+x],"ellipsis upload pixels");
    for(unsigned i=0;i<config.font.size();i+=2){st8(0x170000,config.font[i]);st8(0x170001,config.font[i+1]);baseline(c);c.r[4].w[0]=0x170000;auto before=c;check(!text_event(c,0x131440)&&!std::memcmp(&before,&c,sizeof c),"original FontList intercepted");}
    // Twenty explicit rows used to publish, then render a 536px named
    // body before its 35px actor tip. Reject before touching the slot proof.
    std::u32string tall;
    for(unsigned line=0;line<20;++line) {
        if(line)tall+=U'\u2028';
        tall+=U"Да";
    }
    bool too_tall=false;
    try{(void)prepare(lowered(tall),17,2);}
    catch(const std::runtime_error &e){too_tall=std::string_view(e.what()).find("balloon safe area")!=std::string_view::npos;}
    check(too_tall&&!ld32(T)&&ld8(T+30)==13,"unfit hard-line reply modified the stock pointer or wrap policy");

    // The same smaller authored message fits an unnamed body, but not a
    // named body with the bottom tip. Use live chrome rather than penalizing
    // all dialogues by reserving the largest possible decoration.
    const auto sixteen=lowered(std::u32string_view(tall).substr(0,47));
    (void)prepare(sixteen);
    check(ld16(T+48)==16,"fitting hard-line reply was changed");
    const auto unnamed=draw(13,0,0,160,50,true);
    check(unnamed.h==16*24+32,"unnamed native body geometry changed");
    visible(unnamed);
    bool named_tall=false;
    try{(void)prepare(sixteen,17,2);}
    catch(const std::runtime_error &e){named_tall=std::string_view(e.what()).find("balloon safe area")!=std::string_view::npos;}
    check(named_tall&&!ld32(T),"hard-line reply did not reserve the live speaker and tail");

    // A translated reply with many automatic wraps can fit at a wider
    // measured width without altering its source glyphs, count or authored CR.
    std::u32string wordy;
    for(unsigned i=0;i<30;++i)wordy+=i==15 ? U"слово\u2028" : U"слово ";
    const auto source=lowered(wordy);
    const auto adapted=prepare(source,17,2,4);
    check(adapted.offsets.size()==179,"adaptive wrap lost a source glyph");
    Bytes glyphs;
    for(auto at:adapted.offsets)glyphs.insert(glyphs.end(),adapted.layout.begin()+at,adapted.layout.begin()+at+2);
    auto want=source;
    const auto hard=std::find(want.begin(),want.end(),'C');
    check(hard!=want.end(),"expected authored CR");
    want.erase(hard,hard+2);want.pop_back();
    check(glyphs==want,"adaptive wrap changed visible bytes");
    const auto resized=draw(13,17,2,160,50,true);
    check(resized.w>40+4*22 && resized.h<=432-35,"adaptive wrap did not resize the actual named body");
    visible(resized);
    unsigned cases=0;
    for(auto body:{U"Тогда приказы госпожи Шурелии должны определять твои действия. В этом твой долг.",
                   U"Тогда приказы госпожи\u2028Шурелии\u2028должны определять твои\u2028действия.\u2028В этом твой долг."}){
    prepare(lowered(body));check(ld16(T+48)>=3,"long case too short to observe expanded height");
    for(unsigned name:{0u,17u})for(unsigned tail:{0u,1u,2u,3u,5u,7u})for(auto xy:{std::pair{160,300},std::pair{600,420},std::pair{-40,-20},std::pair{160,80}}){
        auto original=draw(13,name,tail,xy.first,xy.second,false);auto fixed=draw(13,name,tail,xy.first,xy.second,true);
        check(original.w==fixed.w&&original.h==fixed.h&&fixed.tx-original.tx==fixed.x-original.x&&fixed.ty-original.ty==fixed.y-original.y,"safe-area changed dimensions or detached text");visible(fixed);++cases;
    }
    }
    auto original=draw(13,17,2,160,420,false);check(original.y+original.h>448,"RED control did not reproduce bottom overflow");
    // A genuinely fitting named balloon is unchanged; no blanket movement/scale.
    prepare(lowered(U"Да!"));original=draw(13,17,2,200,200,false);auto fixed=draw(13,17,2,200,200,true);check(!std::memcmp(&original,&fixed,sizeof fixed),"fitting balloon changed");
    auto before=c;config.mode=Mode::observe_only;check(!text_event(c,0x1401e0)&&!std::memcmp(&before,&c,sizeof c),"JP/observe mode changed CPU");
    std::cout<<"PASS transformed native measure/extent/balloon owner; long/bottom/top/side cases="<<cases<<"; start/middle ellipsis, cache, original2279, fast-forward/completion; no game/window/GPU\n";
    return 0;
}catch(const std::exception &e){std::cerr<<"FAIL "<<e.what()<<"\n";return 1;}}
