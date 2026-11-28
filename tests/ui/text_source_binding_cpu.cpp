// Exercise the production cold-start path with a synthetic ELF identity.
#include "fixture_text_overlay.cpp"
#include <iostream>
#include <cstdlib>

namespace ps2 {
alignas(64) std::uint8_t g_ram[kRamSize];
alignas(64) std::uint8_t g_spr[kScratchpadSize];
std::uint8_t slow_ld8(std::uint32_t) { std::abort(); }
}

namespace ps2::at1_text::font_backend {
bool rasterize(char32_t,const NativeFontConfig &,Tile &,std::string &,NativeGlyphMetrics *,int) {
    std::abort();  // Observe-only fixture has no font backend.
}
}

namespace {
void guest_byte_validation() {
    using ps2::at1_text::equal_guest;
    using ps2::at1_text::require;
    for(unsigned size:{1u,2u,15u,16u,31u,32u,63u,64u,234u,4558u,65536u}) {
        std::vector<std::uint8_t> bytes(size);
        for(unsigned i=0;i<size;++i)bytes[i]=std::uint8_t(i*73u+19u);
        // Dialogue/font data, unaligned starts, and the exact RAM end.
        for(auto address:{0x100000u,0x100001u,0x644ef0u,ps2::kRamSize-size}) {
            auto *guest=ps2::g_ram+address;
            std::copy(bytes.begin(),bytes.end(),guest);
            require(equal_guest(address,bytes),"matching source bytes refused");
            for(auto offset:{0u,size/2,size-1}) {
                guest[offset]^=0x80u;
                require(!equal_guest(address,bytes),"changed source byte accepted");
                guest[offset]^=0x80u;
                require(equal_guest(address,bytes),"restored source bytes refused");
            }
        }
        require(!equal_guest(0xfffffu,bytes),"low RAM boundary bypassed");
        require(!equal_guest(ps2::kRamSize-size+1,bytes),"RAM end crossed");
        for(auto address:{ps2::kRamSize,0x70000000u,0x80100000u,0xa0100000u,0xffffffffu})
            require(!equal_guest(address,bytes),"non-direct or wrapping RAM accepted");
    }
    const std::span<const std::uint8_t> empty;
    require(equal_guest(0x100000u,empty) && equal_guest(ps2::kRamSize-1,empty),"empty RAM span refused");
    require(!equal_guest(0xfffffu,empty) && !equal_guest(ps2::kRamSize,empty) &&
            !equal_guest(0x70000000u,empty),"empty span bypassed address bounds");
}
std::vector<std::string> named_reads;
std::vector<std::uint8_t> member;
std::string mode;
std::uint32_t named(std::string_view name, std::size_t limit, std::vector<std::uint8_t> *out) {
    named_reads.emplace_back(name);
    if (mode=="unsplit") return 0;
    if (mode=="named-unreadable") throw std::runtime_error("member changed since admission");
    if (!out || member.size()>limit) throw std::runtime_error("invalid member request");
    *out=member;
    return member.size();
}
}
int main(int argc, char **argv) try {
    using namespace ps2::at1_text;
    require(argc==5,"MODE PACKAGE ELF EVENT required");
    mode=argv[1];
    if(mode=="guest-bytes") {
        guest_byte_validation();
        std::cout<<"PASS "<<mode<<'\n';
        return 0;
    }
    const auto elf=read_file(argv[3],16u<<20);
    auto evd=read_file(argv[4],1u<<20);
    if(mode=="drift") evd[4]^=1;  // Outside either translated span.
    std::vector<std::uint64_t> reads;
    constexpr std::uint64_t first=0x123ull*2048,second=0x876ull*2048;
    SourceReader source{1'366'632'448,[&](std::uint64_t offset,std::span<std::uint8_t> dst) {
        require((offset==first||offset==second)&&dst.size()==evd.size(),"read outside the exact EVD");
        reads.push_back(offset);
        std::copy(evd.begin(),evd.end(),dst.begin());
        return mode!="unreadable";
    }};
    if(mode.starts_with("named") || mode=="unsplit") {
        source.named=named;
        member=evd;
        if(mode=="named-drift") member[4]^=1;
        if(mode=="named-size") member.pop_back();
    }
    std::string why;
    const bool accepted=configure(argv[2],elf,source,Mode::observe_only,{},why);
    if(mode.starts_with("named")) {
        require(reads.empty(), "named event was looked up again through RPK sectors");
        if(mode=="named") {
            require(accepted && config.targets.size()==3,why.c_str());
            require(named_reads==std::vector<std::string>{"Event/1.evd","Event/2.evd"},"wrong named EVD reads");
        } else {
            const auto error=mode=="named-size"?"RPK event size drift":
                             mode=="named-drift"?"actual RPK EVD source drift":"member changed since admission";
            require(!accepted && config.targets.empty() && why.find(error)!=why.npos &&
                    named_reads==std::vector<std::string>{"Event/1.evd"},"named refusal masked or retried");
        }
    } else if(mode=="valid" || mode=="unsplit" || mode=="large"){
        if(mode=="unsplit") require(named_reads==std::vector<std::string>{"Event/1.evd","Event/2.evd"},"missing unsplit probe");
        require(accepted,why.c_str());
        require(config.targets.size()==(mode=="large"?32768:3)&&reads==std::vector<std::uint64_t>{first,second},
                "must check once per distinct translated event; no other RPK reads");
        if(mode=="large"){
            const auto &last=config.events.at(2).records.back();
            require(last.target==32767&&config.events.at(1).records.front().target==0&&
                    config.targets[last.target].event==2&&config.targets[last.target].ordinal==16383&&
                    config.blob.size()==(1u<<20)&&config.guest_blob==0,"V4 boundary index or host pool drift");
        }
    } else if(mode.starts_with("compact-refusal:")) {
        require(!accepted&&config.targets.empty()&&config.blob.empty()&&config.events.empty(),"V4 refusal published partial configuration");
        require(why.find(mode.substr(mode.find(':')+1))!=why.npos,why.c_str());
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
