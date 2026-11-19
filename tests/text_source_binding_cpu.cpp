// Exercise the production cold-start path with a synthetic ELF identity.
#include "fixture_text_overlay.cpp"
#include <iostream>
#include <cstdlib>

namespace ps2::at1_text::font_backend {
bool rasterize(char32_t,const NativeFontConfig &,Tile &,std::string &,NativeGlyphMetrics *,int) {
    std::abort();  // Observe-only fixture has no font backend.
}
}

int main(int argc, char **argv) try {
    using namespace ps2::at1_text;
    require(argc==5,"MODE PACKAGE ELF EVENT required");
    const std::string mode=argv[1];
    const auto elf=read_file(argv[3],16u<<20);
    auto evd=read_file(argv[4],1u<<20);
    if(mode=="drift") evd[4]^=1;  // Outside either translated span.
    std::vector<std::uint64_t> reads;
    constexpr std::uint64_t first=0x123ull*2048,second=0x876ull*2048;
    const SourceReader source{1'366'632'448,[&](std::uint64_t offset,std::span<std::uint8_t> dst) {
        require((offset==first||offset==second)&&dst.size()==evd.size(),"read outside the exact EVD");
        reads.push_back(offset);
        std::copy(evd.begin(),evd.end(),dst.begin());
        return mode!="unreadable";
    }};
    std::string why;
    const bool accepted=configure(argv[2],elf,source,Mode::observe_only,{},why);
    if(mode=="valid"){
        require(accepted,why.c_str());
        require(config.targets.size()==3&&reads==std::vector<std::uint64_t>{first,second},
                "must check once per distinct translated event; no other RPK reads");
    } else {
        if(mode=="drift") require(why.find("actual RPK EVD source drift")!=std::string::npos,"changed EVD must be refused");
        else if(mode=="unreadable") require(why.find("source input read failed")!=std::string::npos,"failed EVD read must be refused");
        else if(mode=="size") require(why.find("RPK event size drift")!=std::string::npos,"different indexed size must be refused");
        else if(mode=="elf") require(why=="actual ELF hash drift","bad ELF must be refused");
        else if(mode=="checksum") require(why=="package checksum drift","bad package checksum must be refused");
        else throw std::runtime_error("unknown mode");
        const bool reads_event=mode=="drift"||mode=="unreadable";
        require(!accepted&&config.targets.empty()&&reads.size()==unsigned(reads_event),
                "refusal leaked targets or read unrelated resources");
    }
    std::cout<<"PASS "<<mode<<'\n';
    return 0;
} catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
