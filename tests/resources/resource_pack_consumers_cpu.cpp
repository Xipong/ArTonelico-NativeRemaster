// Real source selection, bootstrap, DDS and WAV readers. The original text/ELF
// admission endpoint is controlled: this checks selected paths, not retail data.
#include "at1_resource_selection.hpp"
#include "at1_hd_textures.hpp"
#include "ps2/native_lossless_music.hpp"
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
AssetBytes named_resource(std::string_view, std::size_t){
    return std::make_shared<const std::vector<std::uint8_t>>(1, 42);
}
bool is_open(){return true;}

}
namespace ps2::at1_text {
bool supports_elf(std::span<const std::uint8_t> elf){return elf.size()==3 && elf[0]==1;}
struct StoryCandidate {std::string edit;};
void DiscardStory::operator()(StoryCandidate *story) const {delete story;}
PreparedStory prepare_story(const fs::path &package,const ColdTextElf &,const EventFileReader &source,
                            Mode mode,bool proportional,std::string &,const fs::path &edits){
    assert(package==root/"text/story.at1ru" && edits==root/"text/edit.at1text" && mode==Mode::present && proportional);
    const auto bytes = source("Event/1.evd", 1);
    assert(bytes && *bytes == std::vector<std::uint8_t>{42});
    std::ifstream input(edits);
    return PreparedStory(new StoryCandidate{{std::istreambuf_iterator<char>(input),{}}});
}
bool install_story(PreparedStory story,const NativeFontConfig &font,std::string &){
    assert(story && font.proportional);
    edit_text=story->edit;
    core_configured=true;
    return true;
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
    // A prepared candidate owns its snapshot, not global text or mutable
    // file names. Only a checked owner can publish; a fresh boot rereads.
    core_configured=ui_configured=name_configured=font_configured=false;
    const std::array<std::uint8_t,3> elf{1,2,3},bad{2,2,3};
    const ps2::at1_text::ColdTextElf accepted(elf),refused(bad);
    auto prepare=[&]{return ps2::at1_text::prepare_from_environment(accepted,ps2::disc::named_resource);};
    std::string error;
    assert(!ps2::at1_text::install_prepared(prepare(),refused,error) && !error.empty());
    auto text=prepare();
    assert(text.story && !core_configured && !ui_configured && !name_configured && !font_configured);
    {std::ofstream edits(root/"text/edit.at1text");edits<<"edited text";}
    assert(ps2::at1_text::install_prepared(std::move(text),accepted,error) && error.empty());
    assert(core_configured && ui_configured && name_configured && font_configured && edit_text=="first text");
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
    assert(music.load_manifest(pack.source(selection::Slot::music).path, "AT1_LOSSLESS_MUSIC_V3"));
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
    assert(!music.load_manifest(pack.source(selection::Slot::music).path, "AT1_LOSSLESS_MUSIC_V3"));
    std::cout<<"resource pack consumers PASS: text path/edits, real DDS pixels, real PCM loop, original selection\n";
}
