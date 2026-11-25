// No game data: malformed IOP modules and boot ELF inputs are refused cleanly.
// Installed file/catalog admission is covered by test_component_disc_reader.py;
// ISO parsing belongs to offline importer tests. Build: ninja ps2discinputtest, run build/.../ps2discinputtest (prints
// "disc input: 0 failed").
#include "elf.hpp"
#include "iop/iop.hpp"
#include "iop/kernel.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace ps2::iop::kernel {
std::vector<std::uint8_t> read_disc_file(const std::string &path);
}

namespace {
namespace iop = ps2::iop;

int failed = 0, checks = 0;
void check(bool ok, const char *message) {
    ++checks;
    if (!ok) { ++failed; std::fprintf(stderr, "FAIL: %s\n", message); }
}

template <typename T> void put(std::vector<std::uint8_t> &v, std::size_t at, T value) { std::memcpy(v.data() + at, &value, sizeof value); }

// ---- IOP modules (IRX): an ELF with an iopmod program header (type 0x70000080) and one PT_LOAD ----

struct Irx {
    std::uint32_t phoff = 52, iopmod_off = 0x80, load_off = 0x100, filesz = 0x200, memsz = 0x200;
    std::uint32_t text = 0x200, data = 0, bss = 0;
    std::uint32_t shoff = 0, rel_off = 0, rel_size = 0;
    std::uint16_t shnum = 0;
};

std::vector<std::uint8_t> irx(const Irx &m) {
    std::vector<std::uint8_t> elf(0x400);
    std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
    put(elf, 16, std::uint16_t{0xFF80}); put(elf, 18, std::uint16_t{8}); put(elf, 20, 1u);
    put(elf, 28, m.phoff); put(elf, 32, m.shoff); put(elf, 40, std::uint16_t{52}); put(elf, 42, std::uint16_t{32});
    put(elf, 44, std::uint16_t{2}); put(elf, 46, std::uint16_t{40}); put(elf, 48, m.shnum);
    put(elf, 52, 0x70000080u); put(elf, 56, m.iopmod_off);
    put(elf, 84, 1u); put(elf, 88, m.load_off); put(elf, 100, m.filesz); put(elf, 104, m.memsz);
    put(elf, 0x84, 0x1E0u);  // the iopmod record: entry, gp, text, data, bss sizes
    put(elf, 0x8C, m.text); put(elf, 0x90, m.data); put(elf, 0x94, m.bss);
    put(elf, 0x100 + 0x1E0, 0x03E00008u);  // jr ra
    if (m.shnum) { put(elf, 0x300 + 4, 9u); put(elf, 0x300 + 16, m.rel_off); put(elf, 0x300 + 20, m.rel_size); }
    return elf;
}

void irx_tests() {
    iop::reset();
    check(iop::load_module_buffer(irx({}), "valid.irx", "") >= 0, "valid module: loads");
    {
        Irx m; m.shoff = 0x300; m.shnum = 1; m.rel_off = 0x380; m.rel_size = 8;
        check(iop::load_module_buffer(irx(m), "valid-rel.irx", "") >= 0, "valid module with a relocation table: loads");
    }
    const auto refused = [](const Irx &m, const char *message) { check(iop::load_module_buffer(irx(m), "bad.irx", "") == -1, message); };
    { Irx m; m.phoff = 0xFFFFFF00u; refused(m, "program headers past the end: refused"); }
    { Irx m; m.iopmod_off = 0xFFFFFFF0u; refused(m, "iopmod record past the end: refused"); }
    { Irx m; m.memsz = 0x10; m.text = 0x10; refused(m, "file size larger than the module's memory: refused"); }
    { Irx m; m.filesz = 0x10000; m.memsz = 0x10000; m.text = 0x10000; refused(m, "contents past the end of the file: refused"); }
    { Irx m; m.load_off = 0xFFFFFF00u; refused(m, "contents offset past the end: refused"); }
    { Irx m; m.text = 0xFFFFFFC0u; refused(m, "sizes that wrap round 4 GiB: refused"); }
    { Irx m; m.text = 0x00300000u; refused(m, "a module larger than IOP memory: refused"); }
    { Irx m; m.shoff = 0xFFFFFF00u; m.shnum = 1; refused(m, "section headers past the end: refused"); }
    { Irx m; m.shoff = 0x300; m.shnum = 1; m.rel_off = 0x7FFFFFF0u; m.rel_size = 0x80; refused(m, "relocation table past the end: refused"); }
    { Irx m; m.shoff = 0x300; m.shnum = 1; m.rel_off = 0x380; m.rel_size = 0xFFFFFFF8u; refused(m, "relocation table too long: refused"); }
    check(iop::load_module_buffer(irx({}), "valid-again.irx", "") >= 0, "valid module after the refused ones: loads");
}

// ---- the boot ELF: PT_LOAD segments copied into the 32 MiB of EE memory ----

struct Segment { std::uint32_t offset = 0x100, vaddr = 0x00100000, filesz = 0x10, memsz = 0x40; };

// The file holds the segment `s`, and after it `last` when given (a second program header at 84, like the empty entry that ends
// some retail boot ELFs).
bool boot(const Segment &s, std::uint32_t phoff, std::uint32_t &entry, const Segment *last = nullptr) {
    std::vector<std::uint8_t> elf(0x200);
    std::memcpy(elf.data(), "\177ELF\1\1\1", 7);
    put(elf, 24, 0x00100008u); put(elf, 28, phoff); put(elf, 42, std::uint16_t{32}); put(elf, 44, static_cast<std::uint16_t>(last ? 2 : 1));
    put(elf, 52, 1u); put(elf, 56, s.offset); put(elf, 60, s.vaddr); put(elf, 68, s.filesz); put(elf, 72, s.memsz);
    if (last) { put(elf, 84, 1u); put(elf, 88, last->offset); put(elf, 92, last->vaddr); put(elf, 100, last->filesz); put(elf, 104, last->memsz); }
    for (int i = 0; i < 16; ++i) elf[0x100 + i] = static_cast<std::uint8_t>(0xA0 + i);
    const auto path = std::filesystem::temp_directory_path() / "ps2-disc-input-test.elf";
    { std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char *>(elf.data()), static_cast<std::streamsize>(elf.size())); }
    const bool ok = ps2::load_elf(path.string(), entry);
    std::filesystem::remove(path);
    return ok;
}
bool boot(const Segment &s, std::uint32_t phoff = 52) { std::uint32_t entry = 0; return boot(s, phoff, entry); }

void elf_tests() {
    std::memset(ps2::g_ram + 0x100000, 0xEE, 0x80);
    std::uint32_t entry = 0;
    check(boot({}, 52, entry) && entry == 0x00100008u, "valid boot ELF: loads");
    check(ps2::g_ram[0x100000] == 0xA0 && ps2::g_ram[0x10000F] == 0xAF && ps2::g_ram[0x100010] == 0 && ps2::g_ram[0x10003F] == 0 &&
          ps2::g_ram[0x100040] == 0xEE, "valid boot ELF: contents copied, the rest of the segment cleared, nothing more");
    { Segment s; s.memsz = 0xFFF00000u; check(!boot(s), "boot ELF memory size that wraps: refused"); }
    { Segment s; s.offset = 0xFFFFFFF0u; s.filesz = 0x20; s.memsz = 0x20; check(!boot(s), "boot ELF file offset that wraps: refused"); }
    { Segment s; s.vaddr = ps2::kRamSize - 0x10; s.filesz = 0x100; s.memsz = 0x10; check(!boot(s), "boot ELF contents past the end of memory: refused"); }
    check(!boot({}, 0xFFFFFF00u), "boot ELF program headers past the end: refused");

    // The empty entry that ends the boot ELFs of Pro Evolution Soccer 2 and 2008 (as the tester reported them): no contents,
    // 0x800 bytes, wholly past the 32 MiB of memory. Built here without a disc.
    for (const std::uint32_t at : {0x03000000u, 0x04000000u}) {
        char name[96];
        std::uint8_t *const guard = ps2::g_ram + ps2::kRamSize;    // the bytes just past the end of memory must stay as they are
        std::memset(ps2::g_ram + 0x100000, 0xEE, 0x80);
        std::memset(guard, 0x5A, 64);
        Segment empty; empty.vaddr = at; empty.filesz = 0; empty.memsz = 0x800; empty.offset = 0;
        entry = 0;
        std::snprintf(name, sizeof name, "boot ELF with an empty segment at 0x%08X: loads", at);
        check(boot({}, 52, entry, &empty) && entry == 0x00100008u, name);
        std::snprintf(name, sizeof name, "boot ELF with an empty segment at 0x%08X: the real segment copied, nothing else touched", at);
        bool guard_ok = true;
        for (int i = 0; i < 64; ++i) guard_ok = guard_ok && guard[i] == 0x5A;
        check(ps2::g_ram[0x100000] == 0xA0 && ps2::g_ram[0x10000F] == 0xAF && ps2::g_ram[0x100010] == 0 && ps2::g_ram[0x10003F] == 0 &&
              ps2::g_ram[0x100040] == 0xEE && guard_ok, name);
        Segment real = empty; real.filesz = 0x10;               // contents outside memory
        std::snprintf(name, sizeof name, "boot ELF with contents at 0x%08X: refused", at);
        check(!boot({}, 52, entry, &real), name);
        real = empty; real.offset = 0x100; real.filesz = 0x10;
        std::snprintf(name, sizeof name, "boot ELF with contents at 0x%08X listed first: refused", at);
        check(!boot(real, 52, entry), name);
    }
    // Starting inside memory and running past its end stays refused, with or without contents.
    { Segment e; e.vaddr = ps2::kRamSize - 0x400; e.filesz = 0; e.memsz = 0x800; check(!boot({}, 52, entry, &e), "boot ELF empty segment that straddles the end of memory: refused"); }
    { Segment e; e.vaddr = ps2::kRamSize - 0x400; e.filesz = 0; e.memsz = 0xFFFFFFF0u; check(!boot({}, 52, entry, &e), "boot ELF empty segment from inside memory, size that wraps: refused"); }
    // Wholly outside: nothing is written, whatever the size says.
    { Segment e; e.vaddr = 0xFFFFFF00u; e.filesz = 0; e.memsz = 0x800; check(boot({}, 52, entry, &e), "boot ELF empty segment at the top of the address space: ignored"); }
    { Segment e; e.vaddr = ps2::kRamSize; e.filesz = 0; e.memsz = 0x800; check(boot({}, 52, entry, &e), "boot ELF empty segment right at the end of memory: ignored"); }

    // The static translator applies the same bounds: ignore empty or out-of-RAM segments
    // (Champions of Norrath's 0-byte entry at 0, PES 6's 0x03000000, Onimusha's 0x03800000, WRC 3's 0x70000000) and
    // merge overlapping in-RAM BSS headers without allocating outside guest memory.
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

        const auto img = recomp::Image::load(elf);
        check(img.segments().size() == 2 && img.segments()[0].address == 0x00100000u &&
              img.segments()[1].address == 0x00200000u && img.segments()[1].bytes.size() == 0x3000u,
              "Image::load: skips scratchpad/out-of-RAM headers and merges overlapping zero-file-size BSS segments");
    }
}

}

int main() {
    irx_tests();
    elf_tests();
    std::printf("disc input: %d failed of %d checks\n", failed, checks);
    return failed ? 1 : 0;
}

