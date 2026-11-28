#include "ps2/native_lossless_game.hpp"
#include "at1_native_music.hpp"
#include "ps2/memory.hpp"
#include <cassert>
#include <iostream>
namespace ps2 {bool g_watch_on=false;alignas(16) std::uint8_t g_ram[kRamSize]{};std::uint8_t g_spr[kScratchpadSize]{};}
bool untouched_provider(void*,const ps2::at1_native_music::ReplacementRequest&){assert(false);return false;}
int main(int argc,char**argv){assert(argc==2||argc==3);using namespace ps2::at1_native_music;
 assert(configure_replacement(retail_sha256,untouched_provider));
 const auto result=ps2::iop::native_music::inspect_game_lossless_pack(std::filesystem::path(argv[1]),std::cout,argc==3);
 const auto after=replacement_stats();assert(after.enabled&&!after.headers&&!after.blocks&&!after.frames&&!after.rejected);
 return result;
}
