#include "ps2/fpu.hpp"
#define main unused_full_ui_main
#include "../native_ui_text_test.cpp"
#undef main

namespace {
struct Glyph {
    std::uint16_t pair;
    float x,y,z;
    std::uint32_t cell;
    float quad_left,quad_top,quad_right,quad_bottom;
    std::array<std::uint32_t,4> paint;
    bool operator==(const Glyph &) const = default;
};
std::vector<Glyph> glyphs;
constexpr unsigned owner=0x1600000, slot=0xc3f958, terminator=0x1fff000;
}
namespace gen {
void save_location_source(Cpu&);
void save_location_draw(Cpu&,bool);
void resume_save_glyphs(Cpu&);
void save_glyph_quad(Cpu&,unsigned);
void save_number_draw(Cpu&,unsigned);
void save_digit_index(Cpu&);
void unit_0004(Cpu&,unsigned,unsigned);
void unit_000B(Cpu&,unsigned,unsigned);

void unit_000C(Cpu &c,unsigned entry,unsigned) {
    // The font-cache warmup runs before the first projected glyph.
    if(entry==48){save_digit_index(c);return;}
    if(entry==115){check(c.r[31].w[0]==0x12c174,"unexpected glyph cache entry");set32(c.r[2],1);c.pc=c.r[31].w[0];return;}
    check(entry==103 && c.r[31].w[0]==0x12c2ec,"unexpected font warmup");
    c.pc=c.r[31].w[0];
}
}
void record_save_glyph(Cpu &c) {
    // Execute the actual 3D packet constructor; only texture cache residency
    // is stubbed. Observe the four vertices rather than inferring ink from
    // the pen spacing at the earlier call.
    const auto p=c.r[5].w[0], record=c.r[4].w[0];
    Glyph g{std::uint16_t(ld8(p)*256+ld8(p+1)),std::bit_cast<float>(c.f[12]),
        std::bit_cast<float>(c.f[13]),std::bit_cast<float>(c.f[14]),c.r[6].w[0],0,0,0,0,{}};
    gen::save_glyph_quad(c,0);
    const auto f=[&](unsigned off){return std::bit_cast<float>(ld32(record+off));};
    g.quad_left=f(0);g.quad_top=f(4);g.quad_right=f(48);g.quad_bottom=f(52);
    for(unsigned i=0;i<g.paint.size();++i)g.paint[i]=ld32(record+64+i*4);
    check(f(8)==g.z && f(56)==g.z,"retail glyph depth changed");
    // Fractional X positions round in the EE's addition of the whole
    // cell. Compare the resulting vertex in the same precision.
    const auto right=fp::ee::add(c.fcr31,std::bit_cast<unsigned>(g.quad_left),fp::cvt_s_w(g.cell));
    check(std::bit_cast<float>(right)==g.quad_right && g.quad_bottom-g.quad_top==g.cell,
          "retail emitted quad differs from requested cell");
    glyphs.push_back(g);
}
struct Number {float x,y,z;std::string value;bool operator==(const Number&) const=default;};
Number number{};
void format_save_number(Cpu &c) {
    check(c.r[31].w[0]==0x12d6dc && ld32(c.r[5].w[0])==0x6425,"unexpected numeric format");
    const auto text=std::to_string(static_cast<std::int32_t>(c.r[6].w[0]));
    std::copy(text.c_str(),text.c_str()+text.size()+1,g_ram+c.r[4].w[0]);
    set32(c.r[2],text.size());c.pc=c.r[31].w[0];
}
void record_save_number(Cpu &c) {
    check(c.r[31].w[0]==0x12d7dc,"unexpected number draw");
    number={std::bit_cast<float>(c.f[12]),std::bit_cast<float>(c.f[13]),std::bit_cast<float>(c.f[14]),
            reinterpret_cast<const char*>(g_ram+c.r[5].w[0])};
    c.pc=c.r[31].w[0];
}
void load_save_fixture_elf(const Bytes &elf) {
    const auto ph=at1_text::word(elf,28);
    const auto count=elf[44]|(unsigned(elf[45])<<8);
    for(unsigned i=0;i<count;++i) {
        const auto off=ph+i*32;
        if(at1_text::word(elf,off)!=1)continue;
        const auto src=at1_text::word(elf,off+4), va=at1_text::word(elf,off+8), n=at1_text::word(elf,off+16);
        check(va+n<=kRamSize && src+n<=elf.size(),"save fixture ELF segment range");
        std::copy_n(elf.begin()+src,n,g_ram+va);
    }
    st16(0xadeae0+22,512);st16(0xadeae0+24,512);
}
unsigned save_location_source(unsigned area) {
    st16(slot+16,area);
    st32(owner+32768+28872,slot);
    Cpu c{};baseline(c);c.r[12].w[0]=8;c.r[18].w[0]=owner;
    gen::save_location_source(c);
    const auto source=ld32(0x844418+4*area);
    check(ld32(0x42b1a8)==source && ld32(0x42b778)==source,"retail save lookup did not set both location widgets");
    return source;
}
std::vector<Glyph> draw(unsigned widget,bool translated,float depth=1.f,bool yield=false) {
    Cpu c{};baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=widget;
    c.r[6].w[0]=0x1760000;c.r[31].w[0]=terminator;
    st32(0x1760000,std::bit_cast<unsigned>(depth));
    glyphs.clear();
    if(yield){c.budget=220;dialogue_budget=90;}
    gen::save_location_draw(c,translated);
    if(yield){
        unsigned yields=0;
        while(c.pc==(0x12c300u|kUnwind)) {
            ++yields;check(yields<100,"save glyph resume did not converge");
            c.pc=0x12c300;gen::resume_save_glyphs(c);
        }
        dialogue_budget=5000000;check(yields>0,"did not exercise wrapped glyph resume");
    }
    check(c.pc==0x12d640,"save fixture did not run the original 3D text loop");
    return glyphs;
}
void assert_drawn(std::span<const Glyph> run,std::span<const std::uint8_t> text) {
    check(run.size()*2+1==text.size(),"wrong number of projected glyphs");
    for(std::size_t i=0;i<run.size();++i) {
        check(run[i].pair==text[2*i]*256+text[2*i+1],"wrong projected glyph pair");
        check(run[i].cell==run[0].cell && run[i].z==run[0].z && run[i].paint==run[0].paint,"glyph cell, paint or depth changed during run");
        if(i)check((run[i].y==run[i-1].y && run[i].x==run[i-1].x+run[i-1].cell) ||
            (run[i].y==run[0].y+run[0].cell && run[i].x==run[0].x),"broken wrapped glyph spacing");
    }
}
Bytes stock_text(unsigned source) {
    Bytes text;
    for(unsigned i=0;i<128;++i){const auto b=ld8(source+i);text.push_back(b);if(!b)return text;}
    throw std::runtime_error("unexpected unterminated save text");
}
Number draw_number(unsigned widget,float depth) {
    Cpu c{};baseline(c);c.r[4].w[0]=packet_context;c.r[5].w[0]=widget;c.r[6].w[0]=0x1760000;
    // The true type-20 caller's temporary buffer lives in the widget frame.
    c.r[29].w[0]-=672;st32(0x1760000,std::bit_cast<unsigned>(depth));
    gen::save_number_draw(c,0);check(c.pc==0x12d7dc,"numeric leaf not reached");return number;
}
void check_rails(const std::vector<Glyph>&run,const std::vector<Glyph>&caption,const Number&digits) {
    check(!run.empty()&&!caption.empty(),"empty save label");
    // All coordinates are actual projected-primitive inputs in card-local
    // space; both final aspect mappings keep the card on the same board.
    const float origin=run[0].x-run[0].quad_left;
    for(double aspect:{4./3.,16./9.}) {
        const double offset=(360*aspect-480)/2,scale=480./640.;
        const auto screen=[&](float x){return offset+scale*(x+origin);};
        for(const auto& g:run) {
            check(screen(g.quad_right)+12*scale<=screen(caption.front().quad_left)+1e-5,
                  "location quad overlaps time caption rail");
            check(g.y>=run.front().y && g.y+g.cell<=run.front().y+18,"location escaped row height");
        }
        for(const auto& g:caption) {
            check(screen(g.quad_right)+12*scale<=screen(digits.x-origin)+1e-5,
                  "caption quad overlaps actual right-aligned numeric rail");
            check(g.y>=caption.front().y && g.y+g.cell<=caption.front().y+18,"caption escaped row height");
        }
    }
}
int main(int argc,char **argv) {try {
    check(argc==3 || argc==4,"ELF PACKAGE [SLOT_HEADER]");
    const auto elf=at1_text::read_file(argv[1],16u<<20);
    load_save_fixture_elf(elf);
    at1_text::NativeFontConfig font;std::string why;
    check(ui::configure(argv[2],elf,Mode::observe_only,font,why),why.c_str());
    ui::state.mode=Mode::present;
    std::copy(ui::state.blob.begin(),ui::state.blob.end(),g_ram+0xe00000);
    check(ui::publish(0xe00000,why),why.c_str());
    Bytes header(48);if(argc==4)header=at1_text::read_file(argv[3],48);
    else {header[0]=1;header[8]=10;header[16]=169;header[17]=2;}
    check(header.size()==48 && header[0] && header[8]==10 && header[16]+256*header[17]==681,"QA slot header drift");
    std::copy(header.begin(),header.end(),g_ram+slot);
    // The real metadata reader populates hours/minutes and the complete
    // numeric strip for both carousel templates, including a large timer.
    const auto original_seconds=ld32(slot+20);
    for(const unsigned seconds:{0u,804u,19u*3600+37u*60+17u,9999u*3600+59u*60,0xffffffffu}) {
        st32(slot+20,seconds);save_location_source(681);
        for(const auto widget:{0x42b190u,0x42b760u}) {
            const auto time=widget+48,numeric=widget+96;
            const std::array<unsigned,4> values{seconds/3600,0,(seconds%3600)/600,(seconds%600)/60};
            std::array<Number,4> strip;
            for(unsigned i=0;i<strip.size();++i) {
                strip[i]=draw_number(numeric+i*48,-2.1f-float(i)*.1f);
                if(i!=1)check(strip[i].value==std::to_string(values[i]),"retail metadata timer value changed");
            }
            draw(widget,true,-1.9f);draw(time,true,-2.f);
            for(unsigned i=0;i<strip.size();++i)
                check(draw_number(numeric+i*48,-2.1f-float(i)*.1f)==strip[i],"rendering text changed a timer glyph field");
        }
    }
    st32(slot+20,original_seconds);save_location_source(681);
    unsigned translated=0,wrapped=0,stock_overflows=0,cases=0,resumes=0;
    for(unsigned area=0;area<770;++area) {
        const auto source=save_location_source(area);
        const auto row=ui::find_source(source);
        const auto jp=stock_text(source);
        const auto ru=row==ui::state.targets.size()?jp:ui::state.targets[row].target;
        translated+=row!=ui::state.targets.size();
        for(const auto widget:{0x42b190u,0x42b760u}) {
            const auto time=widget+48,numeric=widget+96;
            const auto before=Bytes(g_ram+widget,g_ram+numeric+48);
            for(const auto hours:{0u,19u,9999u,1193046u}) {
                st32(numeric+16,hours);
                const auto digits=draw_number(numeric,-2.1f);
                check(digits.value==std::to_string(hours) && digits.x+12*digits.value.size()==ld16(numeric+4),
                      "formatted timer lost its right alignment");
                const auto original=draw(widget,false,-1.9f);
                assert_drawn(original,jp);
                stock_overflows+=original.back().x+original.back().cell>ld16(time+4);
                // No UI package on a Japanese boot; the common geometry still
                // protects overflowing stock names. Observe-only is unchanged.
                ui::state.configured=false;
                const auto fitted_jp=draw(widget,true,-1.9f),caption_jp=draw(time,true,-2.f);
                ui::state.configured=true;
                assert_drawn(fitted_jp,jp);assert_drawn(caption_jp,stock_text(ld32(time+24)));
                check_rails(fitted_jp,caption_jp,digits);
                const auto fitted_ru=draw(widget,true,-1.9f),caption_ru=draw(time,true,-2.f);
                assert_drawn(fitted_ru,ru);
                const auto time_row=ui::find_source(ld32(time+24));
                check(time_row<ui::state.targets.size(),"missing time caption");
                assert_drawn(caption_ru,ui::state.targets[time_row].target);
                check_rails(fitted_ru,caption_ru,digits);
                check(fitted_ru.front().x==original.front().x && fitted_ru.front().y==original.front().y && fitted_ru.front().z==original.front().z && fitted_ru.front().paint==original.front().paint,
                    "changed location anchor/animation");
                if(fitted_ru.back().y!=fitted_ru.front().y) {
                    ++wrapped;
                    if(resumes<8){check(draw(widget,true,-1.9f,true)==fitted_ru,"wrapped glyph resume changed output");++resumes;}
                }
                if(area==0&&hours==9999&&widget==0x42b190){
                    const unsigned legacy_cell=(ld16(numeric+4)-6*digits.value.size()-ld16(time+4)-12)/caption_ru.size();
                    const auto legacy_right=ld16(time+4)+legacy_cell*caption_ru.size();
                    check(legacy_right>digits.x,"legacy numeric overlap not reproduced");
                    std::cout<<"LEGACY_TIME right="<<legacy_right<<" actual_digits_left="<<digits.x<<"\n";
                }
                ui::state.mode=Mode::observe_only;
                check(draw(widget,true,-1.9f)==original,"observe-only changed stock output");
                ui::state.mode=Mode::present;
                check(draw_number(numeric,-2.1f)==digits,"timer itself changed after drawing text");
                ++cases;
            }
            st32(numeric+16,at1_text::word(before,112));
            check(equal_guest(widget,before),"save descriptors changed while drawing");
            // Negative control: reject an unknown following owner.
            st16(time+12,14);check(draw(widget,true)==draw(widget,false),"unrecognized following owner admitted");st16(time+12,15);
        }
    }
    // Controlled cold font metrics exercise the actual 3D leaf, including
    // proportional spaces. Stock/observe-only coverage above stays independent.
    ui::state.proportional=true;
    seed_ui_fixture_metrics({5,0});
    const auto space=translated_glyph_cp932(U' ');
    const auto check_spacing=[&](const std::vector<Glyph> &run,const Bytes &text,float right) {
        check(!run.empty() && text.size()==2*run.size()+1,"proportional save label lost characters");
        unsigned pen=0,unwrapped=0;
        for(std::size_t i=0;i<run.size();++i) {
            const auto &g=run[i];
            if(i && g.y!=run[i-1].y)pen=0;
            check(g.pair==text[2*i]*256+text[2*i+1] && g.cell==run.front().cell &&
                  g.x==run.front().x+float(pen*g.cell)/24.f &&
                  g.z==run.front().z && g.paint==run.front().paint,
                  "projected glyph ignored its measured advance, depth or paint");
            const unsigned advance=g.pair==space?5:at1_text::translated_glyph_scalar(g.pair)?10:24;
            pen+=advance;
            unwrapped+=i+1==run.size()?24:advance; // last quad, not just its advance
        }
        if(run.front().x+unwrapped*18/24.f<=right)
            check(run.front().cell==18 && run.back().y==run.front().y,
                  "translated save label needlessly shrank or wrapped");
    };
    unsigned proportional=0;
    for(unsigned area=0;area<770;++area) {
        const auto row=ui::find_source(save_location_source(area));
        if(row==ui::state.targets.size())continue;
        for(const auto widget:{0x42b190u,0x42b760u}) {
            const auto time=widget+48,numeric=widget+96;
            const auto timer_row=ui::find_source(ld32(time+24));
            for(unsigned hours:{0u,19u,9999u,1193046u}) {
                st32(numeric+16,hours);
                const auto digits=draw_number(numeric,-2.1f);
                const auto location=draw(widget,true,-1.9f),caption=draw(time,true,-2.f);
                check_rails(location,caption,digits);
                check_spacing(location,ui::state.targets.at(row).target,caption.front().x-12);
                check_spacing(caption,ui::state.targets.at(timer_row).target,digits.x-12);
                if(!hours)check(caption.front().cell==18 && caption.back().y==caption.front().y,
                               "short timer needlessly shrank the proportional caption");
                if(proportional<8)check(draw(time,true,-2.f,true)==caption,"proportional resume drift");
                ++proportional;
            }
        }
    }
    check(proportional==translated*8,"incomplete proportional carousel coverage");
    st16(slot+16,681);check(equal_guest(slot,header),"save header changed while drawing");
    check(translated>0 && wrapped>0 && stock_overflows>0 && resumes>0,"catalog did not exercise the overflow and wrap cases");
    std::cout<<"SAVE_LOCATION all_770=PASS both_widgets=PASS cases="<<cases<<" translated="<<translated<<" wrapped="<<wrapped<<" stock_overflows="<<stock_overflows<<" resumes="<<resumes<<"\n";
    std::cout<<"SAVE_TIME actual_right_aligned_digits=PASS both_modes=PASS proportional="<<proportional<<"\n";
    return 0;
}catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 1;}}
