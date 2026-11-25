#include "at1_battle_numbers.hpp"
#include "at1_battle_text.hpp"
#include "at1_battle_glyphs.hpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

using namespace at1::battle_numbers;

namespace {
Row stat(int current,int maximum,int step=16) {
    const auto a=format(current), b=format(maximum);
    assert(a && b);
    constexpr int right=120*16, y=40*16;
    const auto row=pair({*a,right-int(a->size*9)*step,y,step},
                        {*b,right+(45-int(b->size*9))*step,y,step});
    assert(row);
    return *row;
}
std::string text(const Row &row) {
    std::string out;
    for (unsigned i=0;i<row.glyphs();++i) out.push_back(row.scalar(i));
    return out;
}
void runtime_snapshot(const char *path) {
    namespace battle = at1::battle_text;
    const std::filesystem::path fixture(path);
    {
        std::ofstream synthetic(path);
        synthetic << "AT1BATTLE1\nstat.hp\tEnergy\nformat.burst\t%{value}\n";
    }
    const auto &first = battle::load_runtime(fixture);
    {
        std::ofstream synthetic(path);
        synthetic << "AT1BATTLE1\nstat.hp\tCharge\nformat.burst\t{value}%\n";
    }
    assert(battle::load(fixture).stats[0] == U"Charge");
    const auto &again = battle::load_runtime(fixture);
    assert(&again==&first && again.stats[0]==U"Energy");
    constexpr std::array<std::u32string_view, 1> amount{U"47"};
    assert(at1::named_text::render(*again.formats[battle::burst_format], amount)==U"%47");
}
void authored_formats() {
    namespace battle = at1::battle_text;
    constexpr auto tests = "AT1BATTLE1\r\n"
                           "format.stats\t{max}/{current}\r\n"
                           "format.burst\t%{value}\r\n";
    const auto table = battle::parse(tests);
    const auto stats = stat(12,34);
    const auto percent = *percentage({*format(25),50*16,40*16,16});
    const auto &stats_program = *table.formats[battle::stats_format];
    const auto &percent_program = *table.formats[battle::burst_format];
    assert(detail::formatted_text(stats,stats_program) == U"34/12");
    assert(detail::formatted_text(percent,percent_program) == U"%25");
    const auto old_table = battle::parse("AT1BATTLE1\nstat.hp\tEnergy\n");
    assert(old_table.stats[0]==U"Energy" && !old_table.formats[0] && !old_table.formats[1]);

    constexpr auto pixel = [](unsigned x, unsigned y) { return 0x80000000u | (y << 12) | x; };
    const auto render = [&](const Row &row, const at1::named_text::Program *override) {
        std::vector<std::uint32_t> output(row.width()*row.height());
        assert(paint_display(row,override,pixel,output));
        return output;
    };
    const auto original = render(stats,nullptr);
    const auto edited = render(stats,&stats_program);
    const auto first = std::find_if(edited.begin(),edited.end(),[](auto color){return color>>24;});
    assert(original!=edited && first!=edited.end());
    const auto first_cell = glyph(Kind::stats,'3');
    assert(*first==pixel(first_cell.u,first_cell.v));
    assert(std::size_t(first-edited.begin())==stats.width()-5*9);

    const auto unchanged = at1::named_text::compile("{current}/{max}",battle::stats_fields);
    const auto overflow = at1::named_text::compile(std::string(40,' ')+
                                                  "{current}/{max}",battle::stats_fields);
    const auto unknown_glyph = at1::named_text::compile("{current} из {max}",battle::stats_fields);
    assert(unchanged && overflow && unknown_glyph);
    assert(render(stats,&*unchanged)==original);
    assert(render(stats,&*overflow)==original);
    assert(render(stats,&*unknown_glyph)==original);
    assert(render(percent,&percent_program)!=render(percent,nullptr));

    for (auto rejected: {"format.stats\t{max}\n", "format.stats\t{max}{current}{current}\n",
                         "format.burst\t{value}%}\n", "format.burst\t{value}%\t\n",
                         "format.burst\t{value}%\nformat.burst\t{value}%\n"}) {
        bool refused=false;
        try { (void)battle::parse(std::string("AT1BATTLE1\n")+rejected); }
        catch (const std::runtime_error &) { refused=true; }
        assert(refused);
    }
}
}
int main(int argc,char **argv) {
    assert(argc==2 || argc==3);
    runtime_snapshot(argv[1]);
    authored_formats();
    assert(format(0)->text()=="0");
    assert(format(7)->text()=="7");
    assert(format(999999)->text()=="999999");
    assert(!format(-1) && !format(1000000) && !format(INT32_MAX));
    assert(text(stat(576,576))=="576/576");
    assert(text(stat(745,745))=="745/745");
    assert(text(stat(1926,1926))=="1926/1926");
    assert(text(stat(2473,2617))=="2473/2617");
    assert(text(stat(514,576,12))=="514/576");
    const auto a=stat(2083,2617);
    const auto b=stat(2077,2617);
    assert(a.width()==b.width() && a.height()==14 && a.delimiter_x()==a.current.x+37*16);
    assert(a.maximum.x==a.delimiter_x()+8*16);
    auto far=a.maximum;far.x-=9*16;far.number=*format(26170);
    assert(!pair(a.current,far)); // no collapsing an overlapping fifth max glyph
    far=a.maximum;++far.y;
    assert(!pair(a.current,far));

    const auto burst=percentage({*format(999999),50*16,40*16,16});
    assert(burst && text(*burst)=="999999%" && burst->width()==136 && burst->height()==22);
    assert(burst->scalar(burst->storage_position(0))=='%');
    const auto elma_burst=percentage({*format(510),50*16,40*16,16});
    assert(elma_burst && text(*elma_burst)=="510%" && elma_burst->width()==79);
    assert(text(*percentage({*format(2130),50*16,40*16,16}))=="2130%");
    assert(!percentage({*format(2130),600*16,40*16,16}));

    if (argc==3) {
        std::ifstream input(argv[2],std::ios::binary);
        assert(input);
        at1::resources::SourceAsset asset{"fixture","fpack/battle.fp","res/TIM/battle/AT_BATTLE.tm2.lzr",
            0,0,0,{std::istreambuf_iterator<char>(input),{}}};
        at1::resources::SourceCatalog catalog{};
        catalog.assets.push_back(std::move(asset));
        const auto atlas=at1::battle_glyphs::find_atlas(catalog);
        assert(atlas);
        const auto raster=[&](const Row &row) {
            std::vector<std::uint32_t> pixels(row.width()*row.height());
            assert(paint(row,[&](unsigned x,unsigned y){return atlas->pixel(x,y);},pixels));
            assert(std::any_of(pixels.begin(),pixels.end(),[](auto c){return c>>24;}));
            assert(std::none_of(pixels.begin(),pixels.end(),[](auto c){return (c>>24)>128;}));
            return pixels;
        };
        const auto first=raster(a), second=raster(b);
        bool changed=false;
        for (unsigned y=0;y<a.height();++y) for (unsigned x=0;x<a.width();++x) {
            if (first[y*a.width()+x]==second[y*a.width()+x]) continue;
            changed=true;
            assert(x<36); // current value only
        }
        assert(changed);
        for (int max:{1000,2000,3000,4000,5000,6000,7000,8000,9000})
            raster(stat(1,max,12));
        for (const auto &row : {stat(576,576),stat(745,745),stat(1926,1926),stat(2473,2617),*elma_burst,*burst})
            raster(row);
    }
    std::cout<<"PASS live-value formatting, right alignment, scope, overflow and original numeric glyph masks\n";
}
