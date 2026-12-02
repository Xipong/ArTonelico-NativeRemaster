// Real source selection, bootstrap, DDS and WAV readers. The original text/ELF
// admission endpoint is controlled: this checks selected paths, not retail data.
#include "at1_resource_selection.hpp"
#include "at1_hd_textures.hpp"
#include "native_lossless_music.hpp"
#include "at1_text_bootstrap.hpp"
#include "at1_text_source.hpp"
#include "at1_ui_text.hpp"
#include "at1_name_text.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include <cassert>
#include <iostream>
#include <iterator>

namespace fs=std::filesystem;
namespace selection=at1::resource_selection;
fs::path root;
bool core_configured=false,ui_configured=false,name_configured=false,font_configured=false;
std::string edit_text;
namespace ps2::disc {
std::uint32_t named_resource(std::string_view, std::size_t, std::vector<std::uint8_t> *){return 0;}
bool is_open(){return true;}
std::optional<Entry> find(const std::string &name){assert(name=="RPK.BIN");return Entry{0,16,false,1};}
void read_native_file(const Entry &,std::uint64_t offset,void *out,std::size_t bytes){
    assert(offset<=16 && bytes<=16-offset);std::fill_n(static_cast<std::uint8_t *>(out),bytes,42);
}
}
namespace ps2::at1_text {
bool supports_elf(std::span<const std::uint8_t> elf){return elf.size()==3 && elf[0]==1;}
bool configure(const fs::path &package,const ps2::at1_text::ColdTextElf &,const SourceReader &source,
               Mode mode,const NativeFontConfig &,std::string &,const fs::path &edits){
    assert(package==root/"text/story.at1ru" && edits==root/"text/edit.at1text" && mode==Mode::present);
    std::array<std::uint8_t,1> byte{};assert(source.size==16 && source.read(0,byte) && byte[0]==42);
    std::ifstream input(edits);edit_text={std::istreambuf_iterator<char>(input),{}};core_configured=true;return true;
}
bool configure(const fs::path &,const fs::path &,const fs::path &,Mode,const NativeFontConfig &,
               std::string &,const fs::path &){assert(false);return false;}
}
namespace ps2::at1_ui_text {
void set_dialogue_font(const at1_text::NativeFontConfig &font){
    assert(font.proportional && !font.face.empty() && !font.file.empty());font_configured=true;
}
bool configure(const fs::path &package,const ps2::at1_text::ColdTextElf &,at1_text::Mode,
               const at1_text::NativeFontConfig &,std::string &){assert(package==root/"text/basic.at1ui");ui_configured=true;return true;}
bool configure(const fs::path &,const fs::path &,at1_text::Mode,const at1_text::NativeFontConfig &,
               std::string &){assert(false);return false;}
}
namespace ps2::at1_name_text {
bool configure(const fs::path &package,const ps2::at1_text::ColdTextElf &,at1_text::Mode,
               const at1_text::NativeFontConfig &,std::string &,bool){assert(package==root/"text/basic.at1ui");name_configured=true;return true;}
bool configure(const fs::path &,const fs::path &,at1_text::Mode,const at1_text::NativeFontConfig &,
               std::string &){assert(false);return false;}
}
void configure_text(const selection::Pack &pack) {
    core_configured=ui_configured=name_configured=font_configured=false;edit_text.clear();
    for(const auto &[key,value]:pack.environment())assert(ps2::os::set_env(key.c_str(),value));
    assert(ps2::os::set_env("PS2_AT1_TEXT_MODE","present"));
    assert(ps2::os::set_env("PS2_AT1_TEXT_PROPORTIONAL","1"));
    assert(ps2::os::set_env("PS2_AT1_TEXT_FONT_PROFILE",""));
    assert(ps2::os::set_env("PS2_AT1_TEXT_FONT",""));
    std::string error;const std::array<std::uint8_t,3> elf{1,2,3};
    assert(ps2::at1_text::configure_from_environment(elf,error));assert(error.empty());
}
int main(int argc,char **argv) {
    assert(argc==2);root=fs::path(argv[1]);
    const auto pack=selection::Pack::load(root/"sources.at1pack");
    configure_text(pack);assert(core_configured && ui_configured && name_configured && font_configured && edit_text=="first text");
    {std::ofstream edits(root/"text/edit.at1text");edits<<"edited text";}
    configure_text(pack);assert(core_configured && ui_configured && name_configured && font_configured && edit_text=="edited text");
    const auto env=pack.environment();
    at1::hd::OverrideResolver textures;
    textures.configure(env.at("PS2_NATIVE_TEXTURES"),env.at("PS2_AT1_TEXTURE_LOCALE_ROOT"),env.at("PS2_AT1_TEXTURE_FIXES_ROOT"));
    const auto key=at1::hd::normalize_name("0123456789abcdef-00000000.dds");
    const auto *replacement=textures.resolve(key);assert(replacement && replacement->layer==at1::hd::OverrideLayer::user_hd);
    std::ifstream texture(replacement->path,std::ios::binary);
    const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(texture),{}};
    const auto image=at1::hd::parse_dds(bytes);assert(image.width==4 && image.height==4 && image.format==3);
    assert((at1::hd::decode_texel(image,0,0)&0xffffff)==0x0000ff);
    ps2::iop::native_music::LosslessMusicCatalog music;
    assert(music.load_manifest(pack.source(selection::Slot::music).path));
    std::array<std::int16_t,8> left{},right{};assert(music.replace({0,17},3,left,right));
    const int frames[]{3,4,2,3,4,2,3,4};
    for(std::size_t i=0;i<left.size();++i){assert(left[i]==frames[i]*100 && right[i]==-frames[i]*100);}
    const auto original=selection::Pack::load(root/"original.at1pack");
    configure_text(original);assert(!ps2::at1_text::requested() && !core_configured && !ui_configured && !name_configured && !font_configured);
    const auto original_env=original.environment();
    textures.configure(original_env.at("PS2_NATIVE_TEXTURES"),original_env.at("PS2_AT1_TEXTURE_LOCALE_ROOT"),original_env.at("PS2_AT1_TEXTURE_FIXES_ROOT"));
    assert(!textures.resolve(key) && textures.indexed()==0 && original_env.at("AT1_LOSSLESS_MUSIC").empty());
    // Selected corrupt DDS is retained as that source; decoder refusal cannot
    // select a neighbouring pack. Music parser keeps its independent V3 check.
    bool corrupt=false;try{(void)at1::hd::parse_dds(std::span(bytes).first(100));}catch(...){corrupt=true;}assert(corrupt);
    {std::ofstream manifest(root/"music/manifest.txt");manifest<<"broken format\n";}
    assert(!music.load_manifest(pack.source(selection::Slot::music).path));
    std::cout<<"resource pack consumers PASS: text path/edits, real DDS pixels, real PCM loop, original selection\n";
}
