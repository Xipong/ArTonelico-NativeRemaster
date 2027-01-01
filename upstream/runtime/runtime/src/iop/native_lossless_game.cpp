#include "ps2/native_lossless_game.hpp"
#include "ps2/native_lossless_music.hpp"
#include "at1_audio_contract.hpp"
#include "at1_installed_stream.hpp"
#include "at1_resource_selection.hpp"
#include <ostream>
#include <iomanip>
#include <exception>

namespace ps2::iop::native_music {
namespace {
std::shared_ptr<const LosslessMusicCatalog> catalog;
constexpr std::string_view pack_format = "AT1_LOSSLESS_MUSIC_V3";
}
std::shared_ptr<const LosslessMusicCatalog> game_lossless_source() { return catalog; }
int inspect_game_lossless_pack(const std::filesystem::path &manifest,std::ostream &out,bool deep_pcm) {
    LosslessMusicCatalog inspected;std::string error;
    bool valid=false;
    try{valid=inspected.load_manifest(manifest,pack_format,&error);}catch(const std::exception&){error="source inspection failed";}
    out<<"{\"format\":\"at1-music-pack-check-v1\",\"valid\":"<<(valid?"true":"false")
       <<",\"game_binding_verified\":false,\"playback_qualified\":false,\"deep_pcm_requested\":"<<(deep_pcm?"true":"false");
    if(!valid){out<<",\"pcm_fully_verified\":false,\"error\":"<<std::quoted(error)<<",\"tracks\":[]}\n";return 2;}
    unsigned candidates=0;bool comma=false,all_pcm=deep_pcm;
    out<<",\"source_bound_loops_enabled\":true,\"tracks\":[";
    for(const auto &entry:inspected.tracks()) {
        const auto &d=entry.description;
        std::uint64_t verified_frames=0;bool pcm_ok=false;
        if(deep_pcm) {
            try{pcm_ok=inspected.verify_pcm(entry.key,&verified_frames);}catch(const std::exception&){pcm_ok=false;}
            all_pcm=all_pcm&&pcm_ok;
        }
        const char *reason="requires_matching_live_game_header";
        if(entry.key.archive!=0)reason="not_music_archive";
        else if(entry.key.member>=at1::installed_stream::member_count)reason="member_outside_game_range";
        else if(d.frame_count>0x7fffffffu)reason="unsupported_frame_count";
        else if(d.loop&&(!d.loop->begin||d.loop->begin%32))reason="unsupported_loop_geometry";
        const bool candidate=std::string_view(reason)=="requires_matching_live_game_header";
        candidates+=candidate;
        if(comma)out<<',';
        comma=true;
        out<<"{\"archive\":"<<entry.key.archive<<",\"member\":"<<entry.key.member<<",\"sample_rate\":"<<d.sample_rate
           <<",\"source_bits\":"<<d.source_bits<<",\"mixer_bits\":16,\"precision_conversion\":"<<(d.source_bits==24?"true":"false")
           <<",\"channels\":"<<d.channels<<",\"frames\":"<<d.frame_count<<",\"candidate\":"<<(candidate?"true":"false")
           <<",\"reason\":"<<std::quoted(reason)<<",\"loop\":";
        if(d.loop)out<<"{\"begin\":"<<d.loop->begin<<",\"end\":"<<d.loop->end<<'}';else out<<"null";
        if(deep_pcm)out<<",\"pcm_verified\":"<<(pcm_ok?"true":"false")<<",\"verified_prefix_frames\":"<<verified_frames;
        out<<'}';
    }
    out<<"],\"pcm_fully_verified\":"<<(all_pcm?"true":"false")<<",\"candidate_tracks\":"<<candidates<<",\"active_readers_after_probe\":"<<inspected.active_reader_count()<<"}\n";
    if(deep_pcm&&!all_pcm)return 4;
    return candidates?0:3;
}
void disable_game_lossless() {
    catalog.reset();
    at1_native_music::archive_replacement = {};
}
bool configure_game_lossless(std::string_view verified_boot_sha256,const std::filesystem::path &manifest) {
    disable_game_lossless();
    const auto selected=::at1::resource_selection::select(manifest);
    if(!selected.replaced() || verified_boot_sha256!=at1_native_music::retail_sha256)return false;
    ::at1::resource_selection::verify(selected,::at1::resource_selection::Shape::file);
    auto next = std::make_shared<LosslessMusicCatalog>();
    if (!next->load_manifest(selected.path,pack_format)) return false;
    catalog = std::move(next);
    at1_native_music::archive_replacement.enabled = true;
    return true;
}
}
