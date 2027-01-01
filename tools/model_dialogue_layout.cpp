#define STB_TRUETYPE_IMPLEMENTATION
#include "at1_caption_outline.hpp"
#include "at1_text_overlay.cpp"
#include "at1_game_data_layout.hpp"
#include "fixtures/ee_ram_only.hpp"
#include <iostream>

namespace ps2 {
bool preempt(Cpu &) { throw std::logic_error("planner fixture must not run guest code"); }
namespace kernel {
bool allocate_text_blob(Cpu &, std::uint32_t, std::uint32_t,
    std::span<const TextProtectedSpan>, std::uint32_t &, std::string &) {
    throw std::logic_error("planner fixture must not allocate guest text pool");
}
}
}

using namespace ps2;
using namespace ps2::at1_text;
namespace {
constexpr unsigned slot = 0xc3fb98, text = slot + 64;

struct Profile { const char *name; unsigned columns, tail, speaker; };
// Common style-0 shape, common shape with chrome, then an explicitly
// synthetic narrower sensitivity probe. None is a live scene receipt.
constexpr Profile profiles[] {
    {"common-13",13,0,0},
    {"common-13-name-lower-tail",13,2,1},
    {"common-10-stress",10,2,1},
};

void geometry(Profile p) {
    std::fill(g_ram + slot, g_ram + slot + 480, 0);
    st16(text+22,352); st16(text+24,352); st16(text+28,16);
    st8(text+30,p.columns);
    st16(text+174,100); st16(text+176,100);
    st8(slot+40,p.tail);st16(slot+42,p.speaker);
}

bool cr(std::span<const std::uint8_t> b, std::size_t i) {
    return i+1<b.size() && b[i]=='C' && b[i+1]=='R';
}
std::pair<unsigned,unsigned> count_breaks(std::span<const std::uint8_t> b, Grammar grammar) {
    unsigned lines=0, stock=0;
    for (std::size_t i=0;i+1<b.size();) {
        if (b[i]>=128) {
            stock += glyph_index(std::uint16_t(b[i]*256u+b[i+1]))<0 && (b[i]!=0x81 || b[i+1]!=0x40);
            i+=2;
        } else {
            lines += cr(b,i);
            i+=control(b,i,grammar);
        }
    }
    return {lines,stock};
}
void model_metrics(const std::filesystem::path &path, int em, int baseline) {
    // Measured portable fallback, intentionally not a GDI or a drawn sample.
    // Font verifies the configured face hash before handing its bytes to stb.
    const auto bytes=read_file(path,16u<<20);
    const ::at1::caption_outline::Font face(bytes,+[](const ::at1::identity::Hash &hash) {
        return hash==unhex(AT1_DIALOGUE_MODEL_FONT_SHA256);
    });
    const auto measure=[&](char32_t scalar,int inset) -> NativeGlyphMetrics {
        const auto g=face.rasterize_pixels(scalar,em);
        const auto advance=(g.advance+32)/64;
        if(!g.width && scalar==U' ') return {advance,0};
        const auto x=g.x+inset;
        auto y=baseline+g.y;
        if(scalar==U'…') {
            const auto dot=face.rasterize_pixels(U'.',em);
            y=baseline+dot.y+int(dot.height)-int(g.height);
        }
        require(x>=0 && y>=0 && x+int(g.width)<=24 && y+int(g.height)<=24 &&
                advance>0 && advance<=24,"portable glyph exceeds 24px tile");
        return {advance,x+int(g.width)};
    };
    for(int i=0;i<config.glyph_count;++i) config.metrics[i]=measure(glyph_scalar(i),config.virtual_ascii?1:0);
    config.blank=measure(U' ',0);
}
// Exact quantized advance for plain rows. Stateful markup, native inline
// objects and alternate-font runs have geometry outside this metric array.
std::optional<unsigned> max_plain_row_advance(const Slot &layout, Grammar grammar) {
    unsigned pen=0, maximum=0;
    std::size_t op=0;
    for(std::size_t i=0;i+1<layout.layout.size();) {
        if(layout.layout[i]>=128) {
            if(op>=layout.offsets.size() || layout.offsets[op]!=i)return {};
            pen+=layout.advances[op++];
            i+=2;
        } else {
            const auto token=at1_story_controls::parse(layout.layout,i,grammar);
            if(!token)return {};
            if(token.kind==at1_story_controls::Kind::newline) {
                maximum=std::max(maximum,pen);
                pen=0;
            } else if(token.kind!=at1_story_controls::Kind::color)return {};
            i+=token.consumed;
        }
    }
    if(op!=layout.offsets.size())return {};
    return std::max(maximum,pen);
}

std::string hex(std::span<const std::uint8_t> b) {
    std::string s; s.reserve(b.size()*2);
    for (auto v:b) {s.push_back("0123456789abcdef"[v>>4]);s.push_back("0123456789abcdef"[v&15]);}
    return s;
}
}
int main(int argc,char **argv) {
    try {
        require(argc==6 || argc==7,"PACKAGE INSTALLED-DATA TTF EM BASELINE [EDIT_PATH]");
        const auto root=std::filesystem::path(argv[2]);
        std::string why;
        ps2::at1::data::Layout archive;
        if(!archive.open(root/"disc.at1layout",why) || !archive.matches_retail_index())
            throw std::runtime_error("retail installed archive: "+why);
        const auto program=archive.program_image();
        require(bool(program),"installed program missing");
        const auto &elf=*program;
        const ColdTextElf source{RetailElf(elf)};
        require(source.supported(),"retail ELF identity");
        std::copy_n(elf.begin()+RetailElf::file_offset,RetailElf::initialized_size,
                    g_ram+RetailElf::guest_base);
        const EventFileReader events = [&](std::string_view name, std::size_t maximum) {
            return archive.named_resource(name,maximum);
        };
        const auto edits=argc==7 ? std::filesystem::path(argv[6]) : std::filesystem::path{};
        auto story=prepare_story(argv[1],source,events,Mode::present,true,why,edits);
        if(!story)throw std::runtime_error("native story admission: "+why);
        config=std::move(story->next);
        model_metrics(argv[3],std::stoi(argv[4]),std::stoi(argv[5]));
        Cpu cpu{};cpu.r[28].w[0]=0xa7ea70;require(guest_binding(cpu),"real ELF guest binding");
        std::cerr<<"records="<<config.targets.size()<<" events="<<config.events.size()<<"\n";
        std::cout<<"id\tprofile\tstatus\tauthored_cr\tinserted_cr\trows\tmetric_glyphs\tadaptive_width_extra16\tmax_plain_row_advance16\tstock_pairs\tcolumns\tcell_x\tcell_y\tpitch_extra\ttail\tspeaker\tauthored_hex\tlayout_hex\n";
        for (const auto &row:config.targets) {
            if(row.is_choice())continue;
            const auto [authored,stock]=count_breaks(row.replacement,row.grammar);
            for (const auto p:profiles) {
                geometry(p);
                std::cout<<row.id()<<'\t'<<p.name<<'\t';
                const auto suffix=[&](std::span<const std::uint8_t> placed) {
                    std::cout<<stock<<'\t'<<p.columns<<"\t352\t352\t16\t"<<p.tail<<'\t'<<p.speaker
                             <<'\t'<<hex(row.replacement)<<'\t'<<hex(placed)<<'\n';
                };
                try {
                    const auto plan=plan_layout(row,text);
                    const auto [complete,_]=count_breaks(plan.layout,row.grammar);
                    require(complete>=authored,"planner discarded authored line breaks");
                    std::cout<<"modelled\t"<<authored<<'\t'<<complete-authored<<'\t'<<complete+1<<'\t'
                             <<plan.offsets.size()<<'\t'<<plan.adaptive_width_extra<<'\t';
                    if(const auto advance=max_plain_row_advance(plan,row.grammar))std::cout<<*advance;
                    std::cout<<'\t';
                    suffix(plan.layout);
                } catch(const std::runtime_error &error) {
                    std::cout<<error.what()<<'\t'<<authored<<"\t\t\t\t\t\t";
                    suffix({});
                }
            }
        }
        // Keep ownership/corpus scope explicit: no game scene, 4:3/16:9
        // window, typewriter journal, renderer, name/tail painting or GDI.
        return 0;
    } catch (const std::exception &e) {
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
