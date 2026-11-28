// Adapted synthetic regression from ps2-native-recomp f203a0ad (MIT).
// Copyright (c) 2026 Samir Nuri, exoteric33; see upstream/runtime/LICENSE.
#include "eerecomp_gen.hpp"
#include "elf.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>
int failed = 0;
void check(bool ok, const char* why) { if (!ok) { ++failed; std::printf("FAIL %s\n", why); } }
template<class T> void put(std::vector<std::uint8_t>& b, std::size_t at, T value) { std::memcpy(b.data()+at, &value, sizeof value); }
int main(int argc, char** argv) {
    if (argc == 3 && std::string(argv[1]) == "--inspect") {
        std::ifstream file(argv[2], std::ios::binary);
        if (!file) return 2;
        const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
        const auto image = recomp::Image::load(bytes);
        std::printf("entry %08x\n", image.entry());
        for (const auto& s : image.segments()) {
            std::uint64_t hash = 14695981039346656037ull;
            for (auto b : s.bytes) hash = (hash ^ b) * 1099511628211ull;
            std::printf("segment %08x %zu %u %u %016llx\n", s.address, s.bytes.size(), unsigned(s.executable), s.initialized_size, (unsigned long long)hash);
        }
        for (auto w : recomp::code_windows(bytes)) std::printf("window %08x\n", w);
        for (auto [a,n] : recomp::code_segments(bytes)) std::printf("code %08x %u\n", a,n);
        for (auto [a,n] : recomp::file_segments(bytes)) std::printf("file %08x %u\n", a,n);
        return 0;
    }
    // The static translator and code-window scanner apply the same bounds: ignore empty or out-of-RAM segments
    // (Champions of Norrath's 0-byte entry at 0, PES 6's 0x03000000, Onimusha's 0x03800000, WRC 3's 0x70000000) and
    // bound 16 KiB window stepping by each overlay slot's extent (Yu-Gi-Oh! Duelists of the Roses's 833 overlay headers
    // sharing a 32 KiB slot at 0x01E00000).
    {
        std::vector<std::uint8_t> elf(52 + 56 * 32 + 0x100);
        std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
        put(elf, 24, 0x00100008u); put(elf, 28, 52u); put(elf, 42, std::uint16_t{32}); put(elf, 44, std::uint16_t{56});
        const auto add_ph = [&](std::size_t idx, std::uint32_t off, std::uint32_t vaddr, std::uint32_t filesz, std::uint32_t memsz, std::uint32_t flags) {
            const std::size_t at = 52 + idx * 32;
            put(elf, at + 0, 1u); put(elf, at + 4, off); put(elf, at + 8, vaddr);
            put(elf, at + 16, filesz); put(elf, at + 20, memsz); put(elf, at + 24, flags);
        };
        add_ph(0, 52 + 56 * 32, 0x00100000u, 0x20u, 0x40u, 5u);   // main executable code
        add_ph(1, 0, 0x00000000u, 0u, 0u, 7u);                    // empty executable header at 0 (Champions of Norrath)
        add_ph(2, 0, 0x03000000u, 0u, 0x800u, 7u);                // empty executable header past 32 MiB (PES 6 / Onimusha)
        add_ph(3, 0, 0x70000000u, 0u, 0x1000u, 6u);               // scratchpad BSS header (WRC 3)
        add_ph(4, 0, 0x00200000u, 0u, 0x1000u, 6u);               // overlapping non-executable BSS headers
        add_ph(5, 0, 0x00200000u, 0u, 0x3000u, 6u);
        for (std::size_t i = 0; i < 50; ++i)
            add_ph(6 + i, 0, 0x01E00000u, 0u, 0x8000u, 7u);       // 50 overlay headers sharing one 32 KiB slot (2 x 16 KiB units)

        if (argc == 2) { std::ofstream f(argv[1], std::ios::binary); f.write(reinterpret_cast<const char*>(elf.data()), elf.size()); }
        const auto wins = recomp::code_windows(elf);
        check(wins.size() == 2 && wins[0] == 0x01E00000u && wins[1] == 0x01E04000u,
              "code_windows: ignores 0-size and out-of-RAM headers and bounds stepping to the overlay slot");
        const auto img = recomp::Image::load(elf);
        check(img.segments().size() == 2 && img.segments()[0].address == 0x00100000u &&
              img.segments()[1].address == 0x00200000u && img.segments()[1].bytes.size() == 0x3000u,
              "Image::load: skips scratchpad/out-of-RAM headers and merges overlapping zero-file-size BSS segments");
    }
    if (argc == 3 && std::string(argv[2]) == "--compat-only") return failed ? 1 : 0;
    // Local safety guards: fail before allocation/copy, not host overflow.
    for (int variant = 0; variant < 3; ++variant) {
        std::vector<std::uint8_t> elf(100);
        std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
        put(elf, 28, 52u); put(elf, 42, std::uint16_t{32}); put(elf, 44, std::uint16_t{1});
        put(elf, 52, 1u); put(elf, 56, variant == 0 ? 0xFFFFFFF0u : 84u);
        put(elf, 60, 0x100000u); put(elf, 68, variant == 0 ? 32u : 8u);
        put(elf, 72, variant == 1 ? 4u : variant == 2 ? 0xFFFFFFFFu : 32u);
        bool rejected = false;
        try { (void)recomp::Image::load(elf); } catch (const std::runtime_error&) { rejected = true; }
        check(rejected, "malformed segment offset/filesize/memory extent rejected before host copy");
    }
    // PT_LOAD bounds are not sufficient: symbol names used by analysis are
    // untrusted file offsets too, and std::string must not scan past .strtab.
    for (int variant = 0; variant < 5; ++variant) {
        std::vector<std::uint8_t> elf(256);
        std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
        put(elf, 32, 64u);put(elf, 46, std::uint16_t{40});put(elf, 48, std::uint16_t{2});
        put(elf, 64 + 4, 2u);put(elf, 64 + 16, 160u);put(elf, 64 + 20, 16u);put(elf, 64 + 24, 1u);
        put(elf, 104 + 4, 3u);put(elf, 104 + 16, 192u);put(elf, 104 + 20, 4u);
        put(elf, 160, variant == 1 ? 4u : 1u);put(elf, 164, 0x100000u);elf[172]=2;
        std::memcpy(elf.data()+192,"\0fn\0",4);
        if(variant==2)elf[195]='x'; // NUL exists later in the file, but not in .strtab.
        if(variant==3)put(elf,64+16,248u); // truncated symbol record
        if(variant==4)put(elf,104+20,0xfffffff0u); // string extent wraps 32 bits
        bool rejected=false;
        try {
            const auto image=recomp::Image::load(elf);
            if(!variant)check(image.symbols().at(0x100000u)=="fn","valid bounded function symbol retained");
        } catch(const std::runtime_error&) {rejected=true;}
        check(rejected==(variant!=0),"symbol record/name/string extent checked before host access");
    }
    // Header extents and record sizes are validated even when no loadable
    // segment/function would otherwise force the parser to read the last row.
    for (int variant = 0; variant < 6; ++variant) {
        std::vector<std::uint8_t> elf(256);
        std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
        if (variant < 3) {
            put(elf, 28, variant == 2 ? 0xfffffff0u : 64u);
            put(elf, 42, std::uint16_t(variant == 0 ? 16 : 32));
            put(elf, 44, std::uint16_t(variant == 1 ? 7 : 1));
        } else {
            put(elf, 32, variant == 5 ? 0xfffffff0u : 64u);
            put(elf, 46, std::uint16_t(variant == 3 ? 20 : 40));
            put(elf, 48, std::uint16_t(variant == 4 ? 6 : 1));
        }
        bool rejected = false;
        try { (void)recomp::Image::load(elf); }
        catch (const std::runtime_error&) { rejected = true; }
        check(rejected, "invalid header record size or complete table extent rejected");
    }
    std::printf("recompiler ELF bounds: %d failed\n", failed);
    return failed ? 1 : 0;
}
