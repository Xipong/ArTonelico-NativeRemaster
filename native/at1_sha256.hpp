#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
#include <string>

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <cpuid.h>
#include <immintrin.h>
#endif

// SHA-256 for exact asset and executable identity; no platform provider.
namespace at1::identity {
using Hash = std::array<std::uint8_t, 32>;
inline std::string hex(const Hash &h) {
    static constexpr char digits[]="0123456789abcdef";
    std::string s; s.reserve(64);
    for (auto b:h) { s+=digits[b>>4]; s+=digits[b&15]; }
    return s;
}
class Sha256 {
    std::uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::array<std::uint8_t,64> pending{};
    std::uint64_t length{};

    alignas(16) static constexpr std::uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};

    void block(const std::uint8_t *p) {
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (std::uint32_t(p[4*i]) << 24) | (std::uint32_t(p[4*i+1]) << 16) |
                   (std::uint32_t(p[4*i+2]) << 8) | p[4*i+3];
        for (int i = 16; i < 64; ++i)
            w[i] = w[i-16] + (std::rotr(w[i-15],7) ^ std::rotr(w[i-15],18) ^ (w[i-15] >> 3)) +
                   w[i-7] + (std::rotr(w[i-2],17) ^ std::rotr(w[i-2],19) ^ (w[i-2] >> 10));
        auto a=h[0],b=h[1],c=h[2],d=h[3],e=h[4],f=h[5],g=h[6],v=h[7];
        for (int i = 0; i < 64; ++i) {
            auto t = v + (std::rotr(e,6) ^ std::rotr(e,11) ^ std::rotr(e,25)) + ((e&f) ^ (~e&g)) + k[i] + w[i];
            auto u = (std::rotr(a,2) ^ std::rotr(a,13) ^ std::rotr(a,22)) + ((a&b) ^ (a&c) ^ (b&c));
            v=g;g=f;f=e;e=d+t;d=c;c=b;b=a;a=t+u;
        }
        h[0]+=a;h[1]+=b;h[2]+=c;h[3]+=d;h[4]+=e;h[5]+=f;h[6]+=g;h[7]+=v;
    }
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
    static bool supports_sha_blocks() noexcept {
        unsigned eax, ebx, ecx, edx;
        return __get_cpuid(1, &eax, &ebx, &ecx, &edx) && (ecx & bit_SSSE3) &&
               (ecx & bit_SSE4_1) && __get_cpuid_count(7, 0, &eax, &ebx, &ecx, &edx) &&
               (ebx & bit_SHA);
    }

    // SHA256RNDS2 consumes the state in ABEF / CDGH order. Keep it in
    // registers across all complete blocks from this update.
    __attribute__((target("sha,ssse3,sse4.1")))
    void sha_blocks(const std::uint8_t *data, std::size_t count) {
        const auto byte_order = _mm_setr_epi8(3,2,1,0,7,6,5,4,11,10,9,8,15,14,13,12);
        auto abcd = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(h)), 0xb1);
        auto efgh = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i *>(h+4)), 0x1b);
        auto abef = _mm_alignr_epi8(abcd, efgh, 8);
        auto cdgh = _mm_blend_epi16(efgh, abcd, 0xf0);

        for (std::size_t block_index=0; block_index<count; ++block_index, data+=64) {
            const auto initial_abef=abef, initial_cdgh=cdgh;
            __m128i schedule[4];
            for (unsigned group=0; group<16; ++group) {
                auto &words=schedule[group%4];
                if (group<4) {
                    words=_mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i *>(data+group*16)), byte_order);
                } else {
                    const auto last=schedule[(group+3)%4];
                    auto next=_mm_sha256msg1_epu32(words, schedule[(group+1)%4]);
                    next=_mm_add_epi32(next, _mm_alignr_epi8(last, schedule[(group+2)%4], 4));
                    words=_mm_sha256msg2_epu32(next, last);
                }
                const auto rounds=_mm_add_epi32(words, _mm_load_si128(reinterpret_cast<const __m128i *>(k+group*4)));
                cdgh=_mm_sha256rnds2_epu32(cdgh, abef, rounds);
                abef=_mm_sha256rnds2_epu32(abef, cdgh, _mm_shuffle_epi32(rounds, 0x0e));
            }
            abef=_mm_add_epi32(abef, initial_abef);
            cdgh=_mm_add_epi32(cdgh, initial_cdgh);
        }
        abcd=_mm_shuffle_epi32(abef, 0x1b);
        efgh=_mm_shuffle_epi32(cdgh, 0xb1);
        _mm_storeu_si128(reinterpret_cast<__m128i *>(h), _mm_blend_epi16(abcd, efgh, 0xf0));
        _mm_storeu_si128(reinterpret_cast<__m128i *>(h+4), _mm_alignr_epi8(efgh, abcd, 8));
    }
#endif
    void blocks(const std::uint8_t *data, std::size_t count) {
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
        static const bool accelerated=supports_sha_blocks();
        if (accelerated) {
            sha_blocks(data,count);
            return;
        }
#endif
        for (std::size_t i=0; i<count; ++i) block(data+i*64);
    }
public:
    void update(std::span<const std::uint8_t> bytes) {
        const auto used=std::size_t(length%pending.size());
        length+=bytes.size();
        if (used) {
            const auto fill=std::min(bytes.size(),pending.size()-used);
            std::copy_n(bytes.begin(),fill,pending.begin()+used);
            if (used+fill<pending.size()) return;
            blocks(pending.data(),1);
            bytes=bytes.subspan(fill);
        }
        const auto count=bytes.size()/pending.size();
        if (count) {
            blocks(bytes.data(),count);
            bytes=bytes.subspan(count*pending.size());
        }
        std::copy(bytes.begin(),bytes.end(),pending.begin());
    }

    Hash finish() const {
        // Short asset identities have no complete message blocks. Reuse the
        // same runtime-selected compressor for their padding as for the body.
        auto final=*this;
        const auto used=std::size_t(length%pending.size());
        final.pending[used]=0x80;
        std::fill(final.pending.begin()+used+1,final.pending.end(),0);
        if (used>=56) {
            final.blocks(final.pending.data(), 1);
            final.pending.fill(0);
        }
        for (unsigned i=0;i<8;++i)
            final.pending[63-i]=std::uint8_t((length*8)>>(8*i));
        final.blocks(final.pending.data(), 1);
        Hash result{};
        for (unsigned i=0;i<result.size();++i)
            result[i]=std::uint8_t(final.h[i/4]>>(24-8*(i%4)));
        return result;
    }
};

inline Hash sha256(std::span<const std::uint8_t> bytes) {
    Sha256 digest;
    digest.update(bytes);
    return digest.finish();
}
}
