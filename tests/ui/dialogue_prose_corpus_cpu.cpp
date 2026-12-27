// Use the same portable metric review as the editorial tool. This is a
// source-pinned, modelled fixture, not proof of a PLAYER scanout or GDI.
#define main unused_editorial_model_main
#include "../../tools/model_dialogue_layout.cpp"
#undef main

namespace {
Bytes wire(std::string_view hex) {
    require(hex.size()%2==0,"hex pair bound");
    Bytes out;
    for(std::size_t i=0;i<hex.size();i+=2) {
        unsigned n=0;
        for(auto c:hex.substr(i,2)) {
            require((c>='0'&&c<='9')||(c>='a'&&c<='f'),"invalid hex");
            n=n*16+unsigned(c<='9'?c-'0':c-'a'+10);
        }
        out.push_back(std::uint8_t(n));
    }
    return out;
}
void check_layout(const Target &target,const Slot &plan) {
    // The full ordered token stream (ordinary glyphs and protected objects)
    // is identical. The only possible insertions are CR at token boundaries.
    std::size_t a=0,b=0;
    while(a+1<target.replacement.size() && b+1<plan.layout.size()) {
        const auto source=std::span(target.replacement).subspan(a);
        const auto dest=std::span(plan.layout).subspan(b);
        const auto src_size=source[0]>=128?2:control(target.replacement,a,target.grammar);
        const auto dst_size=dest[0]>=128?2:control(plan.layout,b,target.grammar);
        if(src_size==dst_size && std::equal(source.begin(),source.begin()+src_size,dest.begin())) {
            a+=src_size;b+=dst_size;
        } else {
            require(cr(plan.layout,b),"layout changed glyph/control content");
            b+=dst_size;
        }
    }
    require(a+1==target.replacement.size() && b+1==plan.layout.size(),"layout lost a source token or added a suffix");
    require(plan.offsets.size()==plan.advances.size() && plan.offsets.size()<=255,"ordinary reveal operation count bound");
    require(plan.d==352 && plan.h==352 && plan.v==16,"typewriter layout changed authored pitch or font cell");
    const auto [rows,_]=count_breaks(plan.layout,target.grammar);
    require(rows<20,"line capacity");
}
}
int main(int argc,char **argv) {
    try {
        require(argc==4,"ELF FONT TSV");
        const auto elf=read_file(argv[1],16u<<20);
        const ColdTextElf source{RetailElf(elf)};
        require(source.supported(),"retail ELF identity");
        std::copy_n(elf.begin()+RetailElf::file_offset,RetailElf::initialized_size,g_ram+RetailElf::guest_base);
        const FontIndex fonts(Bytes(elf.begin()+0x545ef0,elf.begin()+0x545ef0+4558));
        // The current campaign includes virtual ASCII, so use the same inset.
        config.virtual_ascii=true;
        model_metrics(argv[2],20,19);
        std::ifstream input(argv[3]);require(bool(input),"fixture input");
        std::string line;
        unsigned records=0, cases=0;
        while(std::getline(input,line)) {
            const auto one=line.find('\t'),two=line.find('\t',one+1);
            require(one!=std::string::npos && two!=std::string::npos,"fixture TSV fields");
            const auto id=line.substr(0,one);
            const auto original=wire(std::string_view(line).substr(one+1,two-one-1));
            Target row;
            row.event=std::stoul(id.substr(6,id.find('.')-6));
            row.ordinal=std::stoul(id.substr(id.rfind('/')+1));
            row.original=original;row.source_length=unsigned(original.size());
            row.replacement=wire(std::string_view(line).substr(two+1));
            try {
                validate_target(row,fonts);
                prepare_prose_quotes(row);
                for(const auto profile:profiles) {
                    geometry(profile);
                    const auto plan=plan_layout(row,text);
                    check_layout(row,plan);
                    ++cases;
                }
            } catch(const std::exception &e) {throw std::runtime_error(id+": "+e.what());}
            ++records;
        }
        require(records && cases==records*std::size(profiles),"fixture traversal coverage");
        std::cout<<"PASS retained source corpus: "<<records<<" records, "<<cases<<" modelled layouts\n";
        return 0;
    } catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}
}
