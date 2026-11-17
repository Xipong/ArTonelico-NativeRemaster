#include "native_lossless_game.hpp"
#include "native_lossless_music.hpp"
#include "at1_native_music.hpp"
#include <ostream>
#include <iomanip>
#include <exception>

namespace ps2::iop::native_music {
namespace {
LosslessMusicCatalog catalog;
bool allow_source_bound_loops=false;
bool provide(void *,const at1_native_music::ReplacementRequest &request) {
    const TrackKey key{request.archive,request.member};
    const auto info=catalog.describe(key);
    // The native witness proves fresh StartAfs identity and first parsed header.
    // Album edits of a different duration/loop geometry must not silently bind.
    if(!info || (info->loop&&!allow_source_bound_loops) || request.archive!=0 || info->sample_rate!=request.sample_rate ||
       info->sample_rate!=48000 || info->channels!=2 ||
       (info->loop ? (info->loop->begin!=request.loop_begin||info->loop->end!=request.loop_end) : (request.loop_begin||request.loop_end)) ||
       info->frame_count!=request.total_frames || !info->frame_count)return false;
    if(request.phase==at1_native_music::ReplacementPhase::Header)
        return !request.original_header.empty(); // pinned witness checks native header fields
    return catalog.replace(key,request.frame_offset,request.left,request.right);
}
}
int inspect_game_lossless_pack(const std::filesystem::path &manifest,std::ostream &out,bool deep_pcm) {
    LosslessMusicCatalog inspected;std::string error;
    bool valid=false;
    try{valid=inspected.load_manifest(manifest,&error);}catch(const std::exception&){error="source inspection failed";}
    out<<"{\"format\":\"at1-music-pack-check-v1\",\"valid\":"<<(valid?"true":"false")
       <<",\"game_binding_verified\":false,\"playback_qualified\":false,\"deep_pcm_requested\":"<<(deep_pcm?"true":"false");
    if(!valid){out<<",\"pcm_fully_verified\":false,\"error\":"<<std::quoted(error)<<",\"tracks\":[]}\n";return 2;}
    unsigned candidates=0;bool comma=false,all_pcm=deep_pcm;out<<",\"tracks\":[";
    for(const auto &entry:inspected.tracks()) {
        const auto &d=entry.description;
        std::uint64_t verified_frames=0;bool pcm_ok=false;
        if(deep_pcm) {
            try{pcm_ok=inspected.verify_pcm(entry.key,&verified_frames);}catch(const std::exception&){pcm_ok=false;}
            all_pcm=all_pcm&&pcm_ok;
        }
        const char *reason=entry.key.archive!=0?"not_music_archive":entry.key.member>0x7fffffffu?"member_outside_game_range":
            d.loop?(d.loop->begin&&!(d.loop->begin%32)&&!(d.loop->end%32)&&!(d.frame_count%32)?"loop_requires_explicit_opt_in":"unsupported_loop_geometry"):(d.frame_count>0x7fffffffu)?"unsupported_frame_count":"requires_matching_live_game_header";
        const bool candidate=entry.key.archive==0&&entry.key.member<=0x7fffffffu&&!d.loop&&d.frame_count<=0x7fffffffu;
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
    catalog.clear();
    allow_source_bound_loops=false;
}
bool configure_game_lossless(std::string_view verified_boot_sha256,const std::filesystem::path &manifest,bool enable_source_bound_loops) {
    disable_game_lossless();
    if(verified_boot_sha256!=at1_native_music::retail_sha256 || !catalog.load_manifest(manifest))return false;
    allow_source_bound_loops=enable_source_bound_loops;
    return at1_native_music::configure_replacement(verified_boot_sha256,provide);
}
}
