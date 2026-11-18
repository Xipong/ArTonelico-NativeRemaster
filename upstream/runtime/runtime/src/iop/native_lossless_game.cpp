#include "native_lossless_game.hpp"
#include "native_lossless_music.hpp"
#include "native_music_replacement.hpp"
#include "at1_audio_contract.hpp"
#include <ostream>
#include <iomanip>
#include <exception>

namespace ps2::iop::native_music {
namespace {
LosslessMusicCatalog catalog;
std::optional<GamePcmReplacement> replacement;
}
int inspect_game_lossless_pack(const std::filesystem::path &manifest,std::ostream &out,bool deep_pcm) {
    LosslessMusicCatalog inspected;std::string error;
    bool valid=false;
    try{valid=inspected.load_manifest(manifest,&error);}catch(const std::exception&){error="source inspection failed";}
    out<<"{\"format\":\"at1-music-pack-check-v1\",\"valid\":"<<(valid?"true":"false")
       <<",\"game_binding_verified\":false,\"playback_qualified\":false,\"deep_pcm_requested\":"<<(deep_pcm?"true":"false");
    if(!valid){out<<",\"pcm_fully_verified\":false,\"error\":"<<std::quoted(error)<<",\"tracks\":[]}\n";return 2;}
    const bool source_bound_loops=inspected.source_bound_loops_enabled();
    unsigned candidates=0;bool comma=false,all_pcm=deep_pcm;
    out<<",\"source_bound_loops_enabled\":"<<(source_bound_loops?"true":"false")<<",\"tracks\":[";
    for(const auto &entry:inspected.tracks()) {
        const auto &d=entry.description;
        std::uint64_t verified_frames=0;bool pcm_ok=false;
        if(deep_pcm) {
            try{pcm_ok=inspected.verify_pcm(entry.key,&verified_frames);}catch(const std::exception&){pcm_ok=false;}
            all_pcm=all_pcm&&pcm_ok;
        }
        const char *reason="requires_matching_live_game_header";
        if(entry.key.archive!=0)reason="not_music_archive";
        else if(entry.key.member>0x7fffffffu)reason="member_outside_game_range";
        else if(d.frame_count>0x7fffffffu)reason="unsupported_frame_count";
        else if(d.loop&&(!d.loop->begin||d.loop->begin%32))reason="unsupported_loop_geometry";
        else if(d.loop&&!source_bound_loops)reason="loop_requires_explicit_opt_in";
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
    at1_native_music::configure_replacement({},nullptr);
    replacement.reset();
    catalog.clear();
}
bool configure_game_lossless(std::string_view verified_boot_sha256,const std::filesystem::path &manifest,bool enable_source_bound_loops) {
    disable_game_lossless();
    if(verified_boot_sha256!=at1_native_music::retail_sha256 || !catalog.load_manifest(manifest))return false;
    replacement.emplace(catalog,enable_source_bound_loops||catalog.source_bound_loops_enabled());
    return at1_native_music::configure_replacement(verified_boot_sha256,GamePcmReplacement::callback,&*replacement);
}
}
