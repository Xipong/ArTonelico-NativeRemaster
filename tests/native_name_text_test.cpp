// Reuse the existing real-core/UI fixture and its bounded external dependencies.
// Its old main is uncalled and garbage-collected; no production behavior is
// replaced here. Font/cache residency and pool publication are controlled.
#define main unused_existing_ui_main
#include "native_ui_text_test.cpp"
#undef main
#include "../native/at1_name_text.cpp"
#include "at1_native_packets.hpp"
namespace name = ps2::at1_name_text;
namespace ps2::gs {bool submit_native_ui(const at1::native_ui::Canvas &);}
void speaker_dma(std::uint32_t,std::uint32_t);
void speaker_transport_check(void (*)(bool,bool));
bool stop_name_font_upload=false;
std::vector<std::array<unsigned,3>> font_calls;
void capture_name_font(Cpu &c){font_calls.push_back({c.r[5].w[0],c.r[6].w[0],c.r[31].w[0]});}
bool real_name_transport=false;
unsigned packet_base(){return real_name_transport?ld32(packet_context+4):packets;}
Cpu captured_name_entry{};unsigned captured_prefix{};
void capture_name_entry(Cpu &c){if(c.r[5].w[0]==0x417810){captured_name_entry=c;captured_prefix=ld32(packet_context)-packet_base();}}
bool yield_name_flush=false;
unsigned name_flushes{};
namespace gen {
bool fixture_name_flush(Cpu &c,unsigned entry) {
    if(real_name_transport)return false;
    check(entry==259 && c.r[31].w[0]==0x116588 && c.r[4].w[0]==packet_context && ld32(packet_context+48),
          "wrong native speaker flush or no preceding chrome");
    ++name_flushes;
    st32(packet_context+48,0);
    for(unsigned r:{4u,5u,6u,7u})c.r[r].d[0]=0;
    c.pc=yield_name_flush?0x106980:c.r[31].w[0];
    return true;
}
void fixture_name_dma_call(Cpu &c,unsigned entry) {
    const auto ra=c.r[31].w[0];
    check(real_name_transport,"unexpected actual flush platform call");
    if(entry==239) {
        const auto start=packet_base(),end=ld32(packet_context);
        check(ra==0x1069cc && (start==0x70000000 || start==0x70002000) && end>start &&
              c.r[5].w[0]==(0x80000000u|(start&0x3fffu)),"wrong flush DMA bank");
        check(c.r[6].w[0]==(end-start)/16 && end-start<=8192,"wrong flush DMA length");
        speaker_dma(c.r[5].w[0],c.r[6].w[0]);
    } else check((entry==253&&ra==0x106980)||(entry==132&&ra==0x10698c),"unexpected flush precheck boundary");
    c.pc=ra;
}
}
struct Pass {unsigned end,x,y,rgba;};
std::vector<Pass> passes;
Cpu captured_pass{};std::vector<name::Draw> captured_draws;
void capture_name_pass(Cpu &c){auto o=c.r[29].w[0]+464;
    passes.push_back({ld32(packet_context)-packet_base(),ld32(o+8),ld32(o+12),ld32(o+16)});
    captured_pass=c;captured_draws=name::state.draws;}
constexpr unsigned P=0x4177b0,SLOT=0xc3fb98,SP=0x1800000,SENTINEL=0x1fff000;
std::vector<std::uint8_t> saved_ram;
void restore(){std::copy(saved_ram.begin(),saved_ram.end(),g_ram);}
const ui::Target &target(unsigned source){
    auto it=std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[=](auto &t){return t.source==source;});
    check(it!=ui::state.targets.end(),"name UI target missing");return *it;
}
Cpu named(unsigned id,unsigned tail,unsigned anchor){
    passes.clear();
    // Controlled native fade word, not an emulated GS success. Exercise both
    // opaque and partially faded headers; every layer must retain this alpha.
    st32(0xc265dc,anchor?96:128);
    st16(SLOT,0);st8(SLOT+16,anchor);st8(SLOT+18,0);st16(SLOT+28,100);
    st8(SLOT+40,tail);st16(SLOT+42,id);st32(SLOT+20,180);
    st32(SP+16,200);st32(SP+20,54);st32(SP+32,100);st32(SP+36,200);
    st32(SP,200);st64(SP+120,SENTINEL);st16(P+8*48+8,0xffff);
    // The real named function's 128-byte frame is already open at 13fea0.
    Cpu c{};baseline(c);c.r[29].w[0]=SP;c.r[17].w[0]=SLOT+16;
    c.r[22].w[0]=packet_context;c.pc=0x13fea0;
    std::vector<std::uint8_t> slots(g_ram+SLOT,g_ram+SLOT+5*480);
    for(unsigned n=0;n<8 && c.pc!=SENTINEL;++n) {
        if(c.pc==0x106980) {check(yield_name_flush,"unexpected name flush suspension");c.pc=c.r[31].w[0];}
        dispatch(c,0,0);
    }
    check(c.pc==SENTINEL && c.r[29].w[0]==SP+128,"named original continuation/frame");
    check(std::equal(slots.begin(),slots.end(),g_ram+SLOT),"slot/name/tail/lifetime mutation");return c;
}
std::vector<std::uint8_t> packet(){return {g_ram+packets,g_ram+ld32(packet_context)};}
void setup_packets(const ui::Target &t){prepare_cache(t);st8(0xa76fb2,0);st8(0xa76fb3,0);}
bool speaker_glyph(char32_t cp,::at1::native_ui::LabelGlyph &glyph) {
    if(!menu_draw_fixture::raster(cp,glyph)) return false;
    if(cp!=U' ') glyph.advance=40+int(cp%9);
    return true;
}
int name_slot_left16() {
    return int(captured_name_entry.r[6].w[0])+int(static_cast<std::int16_t>(ld16(P+100)))*16;
}
Tile name_ink(unsigned x,unsigned y) {
    Tile tile{};tile[y*12+x/2]=15<<((x%2)*4);return tile;
}
void check_centered_canvas(const at1::native_ui::Canvas &canvas) {
    const int scale=int(canvas.raster_scale), stride=int(canvas.width)*scale;
    int first=stride,last=-1;
    for(unsigned i=0;i<canvas.rgba.size();++i)if(canvas.rgba[i]>>24){
        const int x=int(i%unsigned(stride));first=std::min(first,x);last=std::max(last,x);
    }
    const int slot_center16=name_slot_left16()-1728*16+58*16;
    check(first<=last && std::abs((2*canvas.x*scale+first+last+1)*16-2*slot_center16*scale)<=16,
          "native name ink is not centered in the authored name slot");
}
void verify_outline(const std::vector<std::uint8_t> &bytes,unsigned prefix,unsigned count,unsigned id){
    check(passes.size()==9,"outline did not complete exactly nine native draws");
    constexpr int xy[][2]={{-1,-1},{0,-1},{1,-1},{-1,0},{1,0},{-1,1},{0,1},{1,1},{0,0}};
    constexpr unsigned fill[]={0x1918,0x5138,0x592e,0x2a26,0x09f8,0x2a26,0x592e,0x5138,0x65a6,0x39ce};
    const auto rgb555=id==49?0x09f8u:fill[id-1];
    auto get64=[&](unsigned p){check(p+8<=bytes.size(),"packet field bound");std::uint64_t v=0;for(unsigned j=0;j<8;++j)v|=std::uint64_t(bytes[p+j])<<(8*j);return v;};
    std::vector<std::uint8_t> normalized;unsigned start=prefix;
    for(unsigned pass=0;pass<9;++pass){
        auto &p=passes[pass];unsigned rgb=0x808080;
        if(pass==8){rgb=0;for(unsigned ch=0;ch<3;++ch)rgb|=((((rgb555>>(5*ch))&31)*128+15)/31)<<(8*ch);}
        check(p.x==passes[8].x+unsigned(xy[pass][0]*16) && p.y==passes[8].y+unsigned(xy[pass][1]*16),"native layer position differs from 1px outline");
        check(p.rgba==((passes[0].rgba&0xff000000)|rgb),"native layer did not preserve alpha or expected TIM-derived tint");
        unsigned batch=0,hits=0;
        for(unsigned at=start;at+64<=p.end;at+=16)
            if(get64(at)==((std::uint64_t(13)<<58)|32769) && get64(at+8)==61792){batch=at;++hits;}
        check(hits==1 && batch+64+32*count<=p.end,"missing actual native GS glyph batch");
        if(real_name_transport && count>=1) {
            check(!at1::native_packets::packet_qwc(get64(batch),get64(batch+8)),
                  "name glyph run unexpectedly matches an existing sprite sidecar");
        }
        check(get64(batch+32)==p.rgba,"GS RGBAQ does not carry the layer colour/alpha");
        check((get64(batch+48)&0x7fff)==count,"GS batch glyph count changed between layers");
        std::vector<std::uint8_t> current(bytes.begin()+batch,bytes.begin()+batch+64+32*count);
        // After removing ONLY layer RGB and +/-1 pixel XY, all UVs, dimensions,
        // Z, TEX0, primitive/register tags and alpha must be byte-identical.
        for(unsigned j=0;j<3;++j)current[32+j]=128;
        for(unsigned glyph=0;glyph<count;++glyph)for(unsigned vertex:{72u,88u}){
            auto at=glyph*32+vertex;
            for(unsigned axis=0;axis<2;++axis){unsigned v=current[at+axis*2]|(unsigned(current[at+axis*2+1])<<8);
                v-=unsigned(xy[pass][axis]*16);current[at+axis*2]=v;current[at+axis*2+1]=v>>8;}
        }
        if(pass==0)normalized=current;else check(normalized==current,"outline changed UV/advance/size/GS state instead of native glyph placement");
        start=p.end;
    }
}

bool transport_submit(const at1::native_ui::Canvas &canvas) {
    check(real_name_transport && passes.empty() && ld32(packet_context)==packet_base() &&
          packet_base()==0x70002000 && ld32(packet_context+48)==0,
          "fallback was already produced at the queue offer");
    // Sentinel bytes expose a speculative packet writer even if it hid its cursor.
    check(std::all_of(g_spr+8192,g_spr+16384,[](auto x){return x==0xa5;}),"fallback bank was already written at offer");
    return ps2::gs::submit_native_ui(canvas);
}

void produce_speaker_transport(bool native,bool right) {
    const auto id=right?49u:1u;
    const auto &t=target(right?0x9b2230:0x9b1ca0);
    restore();setup_packets(t);name::state.mode=Mode::present;
    std::fill(g_spr,g_spr+kScratchpadSize,0xa5);
    check(ld32(0xa76bd8)==0x70000000 && ld32(0xa76bdc)==0x70002000 &&
          ld32(0xa76be0)==0x80000000 && ld32(0xa76be4)==0x80002000,"retail flush bank table drift");
    st32(packet_context,0x70000000);st32(packet_context+4,0x70000000);
    real_name_transport=true;
    ui::label_font=speaker_glyph;
    if(native)at1::native_ui::install(transport_submit,nullptr);
    const auto high=name::stats.native_draws;
    auto c=named(id,2,right);
    const auto start=packet_base(),end=ld32(packet_context);
    if(name::stats.native_draws==high) {
        const auto *p=g_spr+(start&0x3fff);
        verify_outline({p,p+end-start},start==0x70000000?captured_prefix:0,t.ordinary.size(),id);
    } else check(name::stats.native_draws==high+1 && passes.empty(),"accepted native name also ran the fallback");
    check(end>start && ld32(packet_context+48),"producer did not leave appendable tail bytes");
    c.r[4].w[0]=packet_context;
    call_native(c,0x10694c); // following normal flush of the remaining bank
    real_name_transport=false;
    ui::label_font=ui::bundled_label_glyph;
}

int main(int argc,char **argv){try{
    check(argc==3||argc==4,"ELF UI-PACKAGE [viola|campaign|none|subset|unchanged|fixed|disabled]");auto elf=at1_text::read_file(argv[1],16u<<20);
    auto ph=at1_text::word(elf,28),count=elf[44]|(unsigned(elf[45])<<8);
    for(unsigned i=0;i<count;++i){auto at=ph+32*i;if(at1_text::word(elf,at)!=1)continue;
        auto off=at1_text::word(elf,at+4),va=at1_text::word(elf,at+8),n=at1_text::word(elf,at+16);
        check(va+n<=kRamSize && off+n<=elf.size(),"ELF segment");std::copy(elf.begin()+off,elf.begin()+off+n,g_ram+va);}
    std::string why;NativeFontConfig font;
    const std::string config_case=argc==4?argv[3]:"";
    if(config_case=="disabled"){
        check(ui::configure({},elf,Mode::present,font,why) && name::configure({},elf,Mode::present,font,why),why.c_str());
        check(!ui::state.configured && !name::state.configured && name::state.draws.empty(),"no-package name mode became active");
        Cpu c{},before=c;check(!name::observe(c,0x116588)&&!name::next_pass(c)&&!std::memcmp(&c,&before,sizeof c),"no-package changed CPU");
        std::cout<<"PASS name optional UI configuration disabled; no game/allocator\n";return 0;
    }
    const auto config_mode=config_case=="fixed"?Mode::present:Mode::observe_only;
    if(config_case=="fixed"){
        font.proportional=false;at1_text::attempted=true;at1_text::config.mode=Mode::present;
        at1_text::config.targets.emplace_back();at1_text::config.blob.assign(16,0);
    }
    if (!ui::configure(argv[2],elf,config_mode,font,why)) throw std::runtime_error(why);
    if (!name::configure(argv[2],elf,config_mode,font,why)) throw std::runtime_error(why);
    if (config_case=="campaign") {
        const auto translated=std::count_if(name::state.rows.begin(),name::state.rows.end(),[](auto &r){return !r.target.empty();});
        check(ui::state.targets.size()>4096 && ui::state.configured && name::state.configured &&
              translated==11 && name::state.descriptor.size()==11*48,"campaign must admit exact eleven source-bound names");
        std::cout<<"PASS boot admission UI="<<ui::state.targets.size()<<" names="<<translated<<'\n';return 0;
    }
    const bool viola=config_case=="viola";
    if(!config_case.empty()&&!viola){
        const auto translated=std::count_if(name::state.rows.begin(),name::state.rows.end(),[](auto &r){return !r.target.empty();});
        if(config_case=="subset")check(name::state.configured&&translated==1&&name::state.descriptor.size()==48,"provided name subset not admitted independently");
        else check(!name::state.configured&&name::state.descriptor.empty(),"optional missing/unchanged/fixed name addon became active");
        check(ui::state.configured,"optional name addon disabled UI");
        std::cout<<"PASS name optional UI configuration "<<config_case<<"; no game/allocator\n";return 0;
    }
    check(name::state.rows.size()==11,"name source binding count");
    check(name::state.rows[7].source==0x9b1d20 && name::state.rows[8].source==0x9b1d00 && name::state.rows[9].source==0x9b1d28,
          "native image IDs differ from 6f2028 getter order: Claire8 Shurelia9 Leard10");
    const auto &caption=name::state.rows.back();
    check(caption.id==49 && caption.source==0x9b2230 && caption.target.empty()!=viola,"exact Viola UI row admission");
    if(viola){
        std::vector<std::uint8_t> expected;
        for(char32_t ch:std::u32string_view(U"Рейватель")){
            const auto cp=russian_cp932(ch);expected.push_back(cp>>8);expected.push_back(cp&255);
        }
        expected.push_back(0);check(caption.target==expected,"authored Viola caption bytes");
    }
    // Real checked shared-pool registration. Its allocation/publication boundary
    // is controlled (the existing kernel stub would trap if actually called).
    at1_text::attempted=true;at1_text::config.mode=Mode::present;
    at1_text::config.targets.emplace_back();at1_text::config.blob.assign(16,0);
    std::uint32_t ui_offset=0;
    check(at1_text::reserve_external_text_blob(ui::state.blob,ui_offset,why),why.c_str());
    name::reserve();
    at1_text::config.guest_blob=0xe00000;
    std::copy(at1_text::config.blob.begin(),at1_text::config.blob.end(),g_ram+at1_text::config.guest_blob);
    ui::state.mode=Mode::present;ui::state.proportional=true;
    for(auto ch:ui::state.glyphs){auto pair=ch>=32&&ch<=126?translated_ascii_cp932(ch):russian_cp932(ch);
        ui::state.metrics.emplace_back(pair,NativeGlyphMetrics{ch==' '?5:10,ch==' '?0:10});}
    auto tile=name_ink(2,3);tile[23*12+3]=15;
    for(auto &row:name::state.rows)if(!row.target.empty()) {
        // Linux controls the low-density font; the AOT pen uses the same
        // advances, with two visible columns at 2 and 6 in each real glyph.
        name::NameInk ink;
        int pen=0;
        for(auto ch:row.text){if(ch!=U' ')check(ink.append(tile,pen),"controlled fallback tile");pen+=ch==U' '?5:10;}
        const auto center=ink.center16();
        check(center.has_value(),"valid translated run refused its slot");
        row.center_offset16=*center;
    }
    check(ui::publish(at1_text::external_text_address(ui_offset,ui::state.blob.size()),why),why.c_str());
    saved_ram.assign(g_ram,g_ram+kRamSize);
    unsigned cases=0;
    unsigned last_id=0,last_source=0;
    for(const auto &row:name::state.rows)if(!row.target.empty())for(unsigned tail:{0u,2u,3u,5u,7u})for(unsigned anchor:{0u,1u}){
        const auto &t=target(row.source);
        restore();setup_packets(t);name::state.mode=Mode::observe_only;
        named(row.id,tail,anchor);auto japanese=packet();auto prefix=captured_prefix;
        std::vector<std::uint8_t> original_template(g_ram+P,g_ram+P+480);
        check(prefix>=12*80 && japanese.size()>=prefix+80,"original name image/body/frame/tail packets");
        restore();setup_packets(t);name::state.mode=Mode::present;
        auto draws=ui::stats.draws,advances=ui::stats.metric_advances,redirects=name::stats.redirected;
        named(row.id,tail,anchor);auto russian=packet();
        check(name::stats.redirected==redirects+1,"native name silently fell through");
        check(ui::stats.draws==draws+9 && ui::stats.metric_advances==advances+9*t.ordinary.size(),"name did not render eight outline layers before the colored fill");
        check(ui::state.scopes.empty(),"name text object scope not retired");
        check(name::state.draws.empty(),"outline retained a native name-frame lifetime");
        verify_outline(russian,prefix,t.ordinary.size(),row.id);
        const auto last_glyph=row.text.find_last_not_of(U' ');
        const auto last_pen=10*int(last_glyph)-5*int(std::count(row.text.begin(),row.text.begin()+last_glyph,U' '));
        const int first_pen=5*int(row.text.find_first_not_of(U' '));
        check(2*(int(passes.back().x)-name_slot_left16())+(first_pen+2+last_pen+7)*16==116*16,
              "translated fallback pen is not centered in the same authored slot");
        check(std::equal(original_template.begin(),original_template.end(),g_ram+P),"original body/name/tail template altered");
        check(captured_prefix==prefix && russian.size()>prefix && std::equal(japanese.begin(),japanese.begin()+prefix,russian.begin()),"body/name-frame packets changed");
        if(tail==2||tail==3||tail==5)check(std::equal(japanese.end()-80,japanese.end(),russian.end()-80),"tail packet changed");
        if(tail==2) {
            using namespace menu_draw_fixture;
            const auto fill=passes.back();
            restore();setup_packets(t);
            const auto before_flush=name_flushes;
            yield_name_flush=anchor!=0;
            native::install(submit,nullptr);ui::label_font=speaker_glyph;
            rasterized.clear();font_calls.clear();
            auto before=menu_draw_fixture::draws;auto claimed=name::stats.native_draws;
            named(row.id,tail,anchor);
            check(menu_draw_fixture::draws==before+1 && presented.raster_scale==4 && passes.empty(),
                  "translated speaker must emit one high-density native canvas instead of nine guest draws");
            check(name::stats.native_draws==claimed+1 && rasterized==row.text && font_calls.empty() &&
                  name_flushes==before_flush+1,"native name changed translated glyphs, skipped chrome flush or used legacy font");
            check(presented.y==int(fill.y/16)-1824+2,"native outline moved from its original baseline");
            check_centered_canvas(presented);
            const auto rgb=[](unsigned c){return (c*255+64)/128;};
            const auto tint=rgb(fill.rgba&255)|(rgb(fill.rgba>>8&255)<<8)|(rgb(fill.rgba>>16&255)<<16);
            const auto opacity=fill.rgba>>24;
            check(std::count(presented.rgba.begin(),presented.rgba.end(),opacity<<24|0xffffff)>0 &&
                  std::count(presented.rgba.begin(),presented.rgba.end(),opacity<<24|tint)>0 &&
                  std::all_of(presented.rgba.begin(),presented.rgba.end(),[=](auto p){return (p>>24)<=opacity;}),
                  "native halo/fill lost TIM-derived color or live opacity");
            auto pixels=packet();
            check(pixels.size()==prefix+80 && std::equal(japanese.begin(),japanese.begin()+prefix,pixels.begin()) &&
                  std::equal(japanese.end()-80,japanese.end(),pixels.end()-80),"native speaker altered adjacent chrome/tail packets");
            if(row.id==1) {
                // Reject exactly the native raster: resume the ordinary call
                // ABI, keep the accepted translation, do not retry submission.
                restore();setup_packets(t);accept=false;
                const auto before=menu_draw_fixture::draws;
                named(row.id,tail,anchor);
                check(menu_draw_fixture::draws==before+1 && packet()==russian,"renderer refusal changed translated fallback packets");
                accept=true;
            }
            yield_name_flush=false;
            native::install(nullptr,nullptr);ui::label_font=ui::bundled_label_glyph;
        }
        last_id=row.id;last_source=row.source;
        ++cases;
    }
    // Last real entry has native width, dynamic right name anchor and both real
    // saved callers. Test every rejection as an identity operation on CPU+RAM.
    auto valid=captured_name_entry;auto memory=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
    // Replay the actual completed last layer, including its exact native frame
    // and the admitted scope. Only the restored RGB differs after finalization.
    auto replay_pass=[&]{std::copy(memory.begin(),memory.end(),g_ram);
        name::state.draws=captured_draws;auto c=captured_pass;
        st32(c.r[29].w[0]+464+16,passes.back().rgba);return c;};
    auto completed=replay_pass();
    check(!name::next_pass(completed) && name::state.draws.empty(),"valid final-layer native frame not retired");
    unsigned corruptions=0;
    auto corrupt=[&](auto mutation){auto c=replay_pass();mutation(c);auto before=c;
        auto ram=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);auto layers=name::stats.layers;bool refused=false;
        try{name::next_pass(c);}catch(const std::runtime_error &e){refused=std::string(e.what()).find("name outline")!=std::string::npos;}
        check(refused && name::stats.layers==layers && !std::memcmp(&before,&c,sizeof c),"corrupt admitted outline did not stop before CPU writes");
        check(std::equal(ram.begin(),ram.end(),g_ram),"corrupt admitted outline wrote guest RAM");++corruptions;};
    corrupt([](Cpu &c){c.r[31].w[0]=0;});
    corrupt([](Cpu &c){st32(c.r[29].w[0]+2216,0);});
    corrupt([](Cpu &c){c.r[21].w[0]+=48;});
    corrupt([](Cpu &c){c.r[23].w[0]=0;});
    corrupt([](Cpu &c){st32(c.r[29].w[0]+464,0);});
    corrupt([](Cpu &c){st8(c.r[29].w[0]+464+16,0);});
    corrupt([](Cpu &c){auto a=c.r[29].w[0]+464+19;st8(a,ld8(a)^1);});
    corrupt([](Cpu &){st32(0x117640,0);});
    corrupt([](Cpu &){st8(at1_text::config.guest_blob+name::state.pool_offset,0);});
    name::state.draws.clear();std::copy(memory.begin(),memory.end(),g_ram);
    auto refuse=[&](auto mutation){std::copy(memory.begin(),memory.end(),g_ram);auto c=valid;mutation(c);auto before=c;
        auto count=name::stats.redirected;auto ram=std::vector<std::uint8_t>(g_ram,g_ram+kRamSize);
        check(!name::observe(c,0x116588) && name::stats.redirected==count && !std::memcmp(&before,&c,sizeof c),"refused name changed CPU");
        check(std::equal(ram.begin(),ram.end(),g_ram),"name callback wrote RAM");};
    refuse([](Cpu &c){c.r[31].w[0]=0;});
    refuse([](Cpu &c){st32(c.r[29].w[0]+32,0);});
    refuse([](Cpu &c){st32(c.r[29].w[0]+48,0);});
    refuse([](Cpu &c){st32(c.r[29].w[0]+8,SLOT+17);});
    refuse([](Cpu &){st8(SLOT+18,1);});
    refuse([](Cpu &){st16(SLOT+28,50);});
    refuse([](Cpu &){st16(SLOT,0xffff);});
    refuse([](Cpu &){st16(SLOT+42,11);});
    refuse([](Cpu &){st16(P+104,0);});
    refuse([](Cpu &){st16(P+100,1);});
    refuse([](Cpu &){st32(0x116588,0);});
    refuse([](Cpu &){st32(0x117638,0);});
    refuse([](Cpu &){st32(0x11763c,1);});
    refuse([](Cpu &){st32(0x117640,0);});
    refuse([](Cpu &){st32(0x117644,0);});
    refuse([&](Cpu &){st8(last_source,0);});
    refuse([&](Cpu &){st8(0x40ff80+(last_id-1)*20,0);});
    refuse([](Cpu &){st8(at1_text::config.guest_blob+name::state.pool_offset,0);});
    refuse([](Cpu &c){c.r[5].w[0]=P;});
    refuse([](Cpu &c){c.r[29].w[0]=kRamSize-16;});
    std::copy(memory.begin(),memory.end(),g_ram);
    // Observing Japanese mode is byte-identical, even on a valid translated name.
    name::state.mode=Mode::observe_only;auto c=valid,before=c;
    check(!name::observe(c,0x116588) && !std::memcmp(&before,&c,sizeof c),"Japanese observe mutation");
    check(!name::next_pass(c) && !std::memcmp(&before,&c,sizeof c),"foreign outline continuation mutation");
    // Unlisted sprites, and ID49 with the original UI package, must execute
    // their original native type0. Neighbouring atlas cells are not aliases.
    for(unsigned id:{11u,48u,49u,50u})if(id!=49||!viola){
        restore();setup_packets(target(0x9b1ca0));name::state.mode=Mode::present;
        auto d=ui::stats.draws,r=name::stats.redirected;named(id,2,1);
        check(ui::stats.draws==d && name::stats.redirected==r && passes.empty(),"unselected name translated by content alias");
    }
    // Same source string through an ordinary UI object must remain a SINGLE
    // unoutlined white draw. Byte-compare it with the name module disabled.
    auto ordinary=[&](Mode mode){restore();name::state.mode=mode;auto &t=target(0x9b1ca0);Cpu c{};
        fresh(c,t.source);setup_packets(t);c.r[4].w[0]=packet_context;c.r[5].w[0]=object_address;
        auto draws=ui::stats.draws;call_native(c,0x13233c);
        check(ui::stats.draws==draws+1 && name::state.draws.empty(),"ordinary UI string acquired name layers");return packet();};
    auto plain=ordinary(Mode::observe_only);auto unchanged=ordinary(Mode::present);
    check(plain==unchanged,"name styling contaminated ordinary UI glyphs/packets");
    {
        using namespace menu_draw_fixture;
        restore();setup_packets(target(0x9b1ca0));name::state.mode=Mode::present;
        native::install(submit,nullptr);ui::label_font=speaker_glyph;
        ui::parse_label_edits("AT1-NATIVE-LABELS-1\nspeaker.1=Герой\nspeaker.10=AAAAAAAAAAAAAAAAAAAAA\n");
        auto before=menu_draw_fixture::draws;rasterized.clear();named(1,2,0);
        check(menu_draw_fixture::draws==before+1 && rasterized==U"Герой" && passes.empty(),
              "speaker edit did not reach the authenticated canvas");
        check_centered_canvas(presented);
        restore();setup_packets(target(0x9b1d28));rasterized.clear();named(10,2,1);
        check(menu_draw_fixture::draws==before+2 && rasterized.starts_with(U"AAAAAAAAAAAAAAAAAAAAA") &&
              rasterized.ends_with(name::state.rows[9].text) && passes.empty(),
              "overlong speaker edit did not fall back to accepted native translation");
        restore();setup_packets(target(0x9b1ca0));name::state.mode=Mode::observe_only;
        rasterized.clear();named(1,2,0);
        check(menu_draw_fixture::draws==before+2 && rasterized.empty() && passes.empty(),"speaker edit escaped the translated owner's mode");
        ui::label_edits={};ui::label_font=ui::bundled_label_glyph;native::install(nullptr,nullptr);
        name::state.mode=Mode::present;
    }
    // Exact one-pixel ink bounds; a changed font must be rejected, not cropped
    // or silently replaced with another face/advance.
    name::NameInk maximum;
    check(maximum.append(name_ink(0,2),0) && maximum.append(name_ink(17,23),96) &&
          maximum.center16()==16,"exact-width outline should fit after centering");
    check(maximum.append(name_ink(18,23),96) && !maximum.center16() &&
          !name::NameInk{}.append(name_ink(1,0),0) && !name::NameInk{}.append(name_ink(1,1),0),
          "cropped outline admitted");
    if(viola)speaker_transport_check(produce_speaker_transport);
    // A separate real native cache-MISS witness reaches the existing glyph
    // provider through type15/UI. Stop BEFORE the first external GS upload,
    // not by fabricating its success. Tiles themselves are controlled patterns.
    restore();setup_packets(target(0x9b1ca0));
    std::fill(g_ram+0xc2ead0,g_ram+0xc2ead0+210*4,0);
    at1_text::config.font.assign(g_ram+0x644ef0,g_ram+0x644ef0+4558);
    at1_text::config.virtual_ascii=true;
    for(auto &tile:at1_text::config.tiles)tile.fill(0xa5);
    auto glyphs=at1_text::stats.glyphs;stop_name_font_upload=true;font_calls.clear();
    bool upload=false;
    try{named(1,2,0);}catch(const std::exception &e){upload=std::string(e.what())=="EXPECTED name font upload boundary";}
    check(upload && !font_calls.empty() && at1_text::stats.glyphs==glyphs+font_calls.size(),"name did not reach actual shared glyph leaf");
    for(auto call:font_calls){check(call[0]<210 && call[1]==0 && call[2]==0x1313c4,"name requires an unproved font bank/caller");
        auto pair=ld16(0xc2ead0+call[0]*4+2);auto owned=at1_text::glyph_index(std::uint16_t(pair));
        check(owned>=0,"name miss cache pair not translated");
        auto dst=0xc2ee20+0x100+(call[0]/21)*24*256+(call[0]%21)*12;
        for(unsigned y=0;y<24;++y)for(unsigned x=0;x<12;++x)check(ld8(dst+y*256+x)==0xa5,"name provider tile/cache layout mismatch");}
    std::cout<<"PASS shared name font leaf: "<<font_calls.size()<<" actual bank0/RA1313c4 calls, exact 24x24 4bpp cache tiles, stopped before GS upload\n";
    check(cases==(viola?110u:100u),"wrong native name case coverage");
    if(viola)std::cout<<"PASS Viola speaker image 49: exact authored caption, 10 native draw cases, original neighbour sprites\n";
    std::cout<<"PASS names: "<<cases<<" actual native producer/list/type15/UI cases, "<<cases*9<<" native GS glyph batches: eight 1px white layers then TIM-coloured fill; exact UV/size/Z/alpha/advance, left/right anchors, 5 tails, 20 identity refusals, "<<corruptions<<" mid-scope corruptions stop before writes, ordinary UI unchanged, outline ink bounds; no game/GDI/GPU execution\n";
    return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}}
