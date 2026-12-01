#pragma once

#include "at1_fmv_frame.hpp"
#include "at1_resource_selection.hpp"
#include "ps2/disc.hpp"
#include "ps2/os.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <memory>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include "at1_model_sha256.hpp"
#endif

namespace ps2::renderer::at1_fmv {

// Verify the actual held component, not the digest text in disc.at1layout.
// This is boot work; neither the open/read nor the digest belongs on EE.
inline subtitles::Hash subtitle_sfd_sha(const disc::Entry &member) {
    constexpr std::size_t chunk = 1u << 20;
#ifdef _WIN32
    struct Algorithm {
        BCRYPT_ALG_HANDLE handle{};
        Algorithm() { BCryptOpenAlgorithmProvider(&handle,BCRYPT_SHA256_ALGORITHM,nullptr,0); }
        ~Algorithm() { if (handle) BCryptCloseAlgorithmProvider(handle,0); }
    };
    static const Algorithm algorithm;
    struct Digest {
        BCRYPT_HASH_HANDLE handle{};
        ~Digest() { if (handle) BCryptDestroyHash(handle); }
    } digest;
    if (!algorithm.handle || BCryptCreateHash(algorithm.handle,&digest.handle,nullptr,0,nullptr,0,0) < 0)
        throw std::runtime_error("cannot start CNG SHA-256");
    auto bytes = std::make_unique_for_overwrite<std::uint8_t[]>(std::min<std::size_t>(member.size,chunk));
#else
    // The portable digest takes a contiguous span; the pack parser already
    // caps each declared source at 128 MiB. I/O uses the same chunks as CNG.
    auto bytes = std::make_unique_for_overwrite<std::uint8_t[]>(member.size);
#endif
    for (std::size_t offset=0; offset<member.size;) {
        const auto size = std::min<std::size_t>(member.size-offset,chunk);
#ifdef _WIN32
        disc::read_native_file(member,offset,bytes.get(),size);
        if (BCryptHashData(digest.handle,bytes.get(),static_cast<ULONG>(size),0) < 0)
            throw std::runtime_error("cannot update CNG SHA-256");
#else
        disc::read_native_file(member,offset,bytes.get()+offset,size);
#endif
        offset += size;
    }
#ifdef _WIN32
    subtitles::Hash result{};
    if (BCryptFinishHash(digest.handle,result.data(),static_cast<ULONG>(result.size()),0) < 0)
        throw std::runtime_error("cannot finish CNG SHA-256");
    return result;
#else
    return ::at1::model_resource::detail::sha256({bytes.get(),member.size});
#endif
}

class SubtitleSource {
    struct Admission {
        std::uint64_t mount{};
        std::size_t component{};
    };
    std::array<Admission,104> admission_{};
    std::vector<subtitles::Movie> movies_;

    static std::vector<subtitles::Movie> load(std::string_view selected) {
        namespace selection = ::at1::resource_selection;
        const auto input = selection::select_utf8(selected);
        selection::verify(input,selection::Shape::file);
        std::vector<std::uint8_t> bytes(subtitles::max_pack_size+1);
        std::ifstream stream(input.path,std::ios::binary);
        if (!stream) throw std::runtime_error("cannot open subtitle pack");
        stream.read(reinterpret_cast<char *>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
        if (stream.bad() || stream.gcount() > static_cast<std::streamsize>(subtitles::max_pack_size))
            throw std::runtime_error("cannot read bounded subtitle pack");
        bytes.resize(static_cast<std::size_t>(stream.gcount()));
        auto parsed = subtitles::parse(bytes);
        if (!parsed) throw std::runtime_error("subtitle pack format or ELF identity mismatch");
        return std::move(*parsed);
    }

public:
    // Call after the real disc mount and before EE starts (or with EE and GS
    // quiescent after a remount). Published Frame pointers borrow this storage.
    void prepare(std::string_view selected) noexcept {
        admission_ = {};
        movies_.clear();
        if (selected.empty()) return;
        const auto start = std::chrono::steady_clock::now();
        unsigned matched = 0;
        std::uint64_t hashed_bytes = 0;
        try {
            movies_ = load(selected);
            for (const auto &movie : movies_) try {
                const auto *retail = retail_movie(movie.record);
                if (!retail || movie.width != retail->geometry.decoded_width() ||
                    movie.height != retail->geometry.decoded_height()) continue;
                const auto member = disc::find(std::string(retail->path));
                if (!member || member->directory || !member->component || !member->mount || member->size != movie.bytes)
                    continue;
                const auto actual = subtitle_sfd_sha(*member);
                hashed_bytes += member->size;
                const bool match = actual == movie.sha;
                if (match) {
                    admission_[movie.record] = {member->mount,member->component};
                    ++matched;
                }
                std::fprintf(stderr,"[native-fmv-subtitles] record=%u source=%s\n",movie.record,
                             match ? "verified" : "original (SFD identity mismatch)");
            } catch (const std::exception &error) {
                std::fprintf(stderr,"[native-fmv-subtitles] record=%u original: %s\n",movie.record,error.what());
            }
        } catch (const std::exception &error) {
            std::fprintf(stderr,"[native-fmv-subtitles] original: %s\n",error.what());
        }
        std::fprintf(stderr,"[native-fmv-subtitles] prepared %u/%zu records, %llu bytes hashed, %.1f ms\n",
                     matched,movies_.size(),static_cast<unsigned long long>(hashed_bytes),
                     std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
    }

    const subtitles::Movie *bound(unsigned record) const noexcept try {
        if (record >= admission_.size() || !admission_[record].component) return nullptr;
        const auto &admitted = admission_[record];
        // disc::find is an in-memory catalog lookup. Never do I/O or repair
        // a missing/stale admission on this frame path.
        const auto member = disc::find(std::string(retail_movie(record)->path));
        if (!member || member->mount != admitted.mount || member->component != admitted.component) return nullptr;
        const auto found = std::lower_bound(movies_.begin(),movies_.end(),record,
            [](const auto &movie, unsigned requested) { return movie.record < requested; });
        return found != movies_.end() && found->record == record ? &*found : nullptr;
    } catch (const std::exception &) { return nullptr; }

    const subtitles::Movie *find(const Frame &frame) const noexcept {
        if (frame.source_picture == subtitles::no_picture) return nullptr;
        const auto *movie=bound(frame.record);
        return movie && frame.source_rate==movie->rate && frame.source_picture<movie->frames ? movie : nullptr;
    }
};

inline SubtitleSource &subtitle_source() {
    static SubtitleSource source;
    return source;
}

} // namespace ps2::renderer::at1_fmv
