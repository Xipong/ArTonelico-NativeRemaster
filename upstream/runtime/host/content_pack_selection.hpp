#pragma once
#include "at1_player_settings.hpp"
#include "ps2/native_lossless_game.hpp"
#include "../runtime/src/render/gpu/at1_hd_textures.hpp"

#include <algorithm>
#include <filesystem>
#include <sstream>
#include <string>
#include <windows.h>

namespace host_content_pack {
inline bool pack_contains(const std::filesystem::path &root,const std::filesystem::path &child) {
    auto r=root.begin(),c=child.begin();
    for(;r!=root.end();++r,++c) {
        if(c==child.end() || CompareStringOrdinal(r->c_str(),-1,c->c_str(),-1,TRUE)!=CSTR_EQUAL)return false;
    }
    return true;
}

// Validate a Windows picker result without changing the settings draft or activating a pack.
inline std::string validate_pack_path(std::filesystem::path selected,bool texture,
                                      const std::filesystem::path &settings_path) {
    namespace fs=std::filesystem;
    selected=selected.lexically_normal();
    while(!selected.has_filename() && selected!=selected.root_path())selected=selected.parent_path();
    at1_player_settings::require(selected.is_absolute()&&selected!=selected.root_path(),"pack must be a distinct absolute location");
    at1_player_settings::no_reparse(selected);
    // Resolve alternative drive/share representations before comparing ownership.
    const auto path=fs::canonical(selected);
    const auto root=fs::canonical(settings_path.parent_path());
    const auto pack=texture?path:path.parent_path();
    at1_player_settings::require(!pack_contains(root,pack)&&!pack_contains(pack,root),"pack and user-data must be separate");
    const auto bytes=path.u8string();
    std::string value(bytes.begin(),bytes.end());
    at1_player_settings::require(!value.empty()&&value.size()<=4096&&value==at1_player_settings::trim(value)&&
        std::none_of(value.begin(),value.end(),[](unsigned char c){return c<32||c==127;}),"path cannot be saved in player settings");
    if(texture) {
        at1_player_settings::require(value.find(';')==std::string::npos,"texture path contains a reserved delimiter");
        ::at1::hd::OverrideResolver check;
        check.configure(value); // exact runtime layout and key checks, no GPU or DDS decoding
        at1_player_settings::require(check.indexed()!=0,"no supported replacement textures");
    } else {
        std::ostringstream report;
        at1_player_settings::require(fs::is_regular_file(path)&&ps2::iop::native_music::inspect_game_lossless_pack(path,report)==0,
                                    "no supported V3 music cues");
    }
    return value;
}
} // namespace host_content_pack