#pragma once
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <span>
// SHA-256 for exact asset and executable identity; no platform provider.
namespace at1::identity {
using Hash = std::array<std::uint8_t, 32>;
class Sha256 {
    std::uint32_t h[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    std::array<std::uint8_t,64> pending{};
    std::uint64_t length{};

    void block(const std::uint8_t *p) {
        static constexpr std::uint32_t k[] = {
            0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
            0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
            0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
            0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
            0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
            0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
            0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
            0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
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
public:
    void update(std::span<const std::uint8_t> bytes) {
        const auto used=std::size_t(length%pending.size());
        length+=bytes.size();
        if (used) {
            const auto fill=std::min(bytes.size(),pending.size()-used);
            std::copy_n(bytes.begin(),fill,pending.begin()+used);
            if (used+fill<pending.size()) return;
            block(pending.data());
            bytes=bytes.subspan(fill);
        }
        while (bytes.size()>=pending.size()) {
            block(bytes.data());
            bytes=bytes.subspan(pending.size());
        }
        std::copy(bytes.begin(),bytes.end(),pending.begin());
    }

    Hash finish() const {
        auto final=*this;
        const auto used=std::size_t(length%pending.size());
        final.pending[used]=0x80;
        std::fill(final.pending.begin()+used+1,final.pending.end(),0);
        if (used>=56) {
            final.block(final.pending.data());
            final.pending.fill(0);
        }
        for (unsigned i=0;i<8;++i)
            final.pending[63-i]=std::uint8_t((length*8)>>(8*i));
        final.block(final.pending.data());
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
