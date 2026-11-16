#include "native_lossless_game.hpp"
#include "native_lossless_music.hpp"
#include "at1_native_music.hpp"

namespace ps2::iop::native_music {
namespace {
LosslessMusicCatalog catalog;
bool provide(void *,const at1_native_music::ReplacementRequest &request) {
    const TrackKey key{request.archive,request.member};
    const auto info=catalog.describe(key);
    // The native witness proves fresh StartAfs identity and first parsed header.
    // Album edits of a different duration/loop geometry must not silently bind.
    if(!info || request.archive!=0 || info->sample_rate!=request.sample_rate ||
       info->sample_rate!=48000 || info->channels!=2 || info->loop ||
       info->frame_count!=request.total_frames || !info->frame_count || info->frame_count%32)return false;
    if(request.phase==at1_native_music::ReplacementPhase::Header)
        return !request.original_header.empty(); // pinned witness checks native header fields
    return catalog.replace(key,request.frame_offset,request.left,request.right);
}
}
void disable_game_lossless() {
    at1_native_music::configure_replacement({},nullptr);
    catalog.clear();
}
bool configure_game_lossless(std::string_view verified_boot_sha256,const std::filesystem::path &manifest) {
    disable_game_lossless();
    if(verified_boot_sha256!=at1_native_music::retail_sha256 || !catalog.load_manifest(manifest))return false;
    return at1_native_music::configure_replacement(verified_boot_sha256,provide);
}
}
