#include "analysis.hpp"
#include "codegen.hpp"
#include "elf.hpp"

#include "ps2/os.hpp"

#include <algorithm>
#include <cstdio>
#include <charconv>
#include <string_view>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

using namespace recomp;

namespace {

std::vector<std::uint32_t> read_entries(const std::string &path) {
    std::ifstream file(ps2::os::path(path));
    if (!file) throw std::runtime_error("cannot open EE entry list: " + path);
    std::vector<std::uint32_t> entries;
    std::string token;
    while (file >> token) {
        if (token[0] == '#') { std::getline(file, token); continue; }
        std::string_view address(token);
        if (address.starts_with("0x") || address.starts_with("0X")) address.remove_prefix(2);
        std::uint32_t pc{};
        const auto end = address.data() + address.size();
        const auto parsed = std::from_chars(address.data(), end, pc, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end || (pc & 3))
            throw std::runtime_error("invalid EE entry: " + token);
        entries.push_back(pc);
    }
    if (file.bad()) throw std::runtime_error("cannot read EE entry list: " + path);
    return entries;
}

int usage() {
    std::fprintf(stderr, "usage: eerecomp <elf> [--entries file] [--indexed-jump-table <jr-hex>]... [--discover-indexed-jump-tables] [--probes file] [--native-plan file [--raw-out dir]] [--fixture-plan file] [--out dir] [--stats]\n");
    return 2;
}

}

int main(int argc, char **argv) {
#ifdef _WIN32
    // argv is in the ANSI code page and loses every character outside it: take the UTF-16 command line and use it as UTF-8
    std::vector<std::string> utf8_args;
    std::vector<char *> utf8_argv;
    int wide_argc = 0;
    if (wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &wide_argc)) {
        for (int i = 0; i < wide_argc; ++i) utf8_args.push_back(ps2::os::utf8(wide[i]));
        LocalFree(wide);
        for (std::string &a : utf8_args) utf8_argv.push_back(a.data());
        utf8_argv.push_back(nullptr);
        argc = wide_argc;
        argv = utf8_argv.data();
    }
#endif
    if (argc < 2) return usage();
    std::string elf_path = argv[1], entries_path, out, probes_path, native_plan, fixture_plan, raw_out;
    Search search;
    bool stats = false;
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--entries" && i + 1 < argc) entries_path = argv[++i];
        else if (arg == "--indexed-jump-table" && i + 1 < argc) {
            const std::string site = argv[++i];
            if (site.empty() || site.size() > 8 || site.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) return usage();
            const auto pc = static_cast<std::uint32_t>(std::stoul(site, nullptr, 16));
            if (pc & 3u) return usage();
            search.indexed_jump_tables.insert(pc);
        }
        else if (arg == "--discover-indexed-jump-tables") search.discover_indexed_jump_tables = true;
        else if (arg == "--stats") stats = true;
        else if (arg == "--out" && i + 1 < argc) out = argv[++i];
        else if (arg == "--probes" && i + 1 < argc) probes_path = argv[++i];
        else if (arg == "--native-plan" && i + 1 < argc) native_plan = argv[++i];
        else if (arg == "--raw-out" && i + 1 < argc) raw_out = argv[++i];
        else if (arg == "--fixture-plan" && i + 1 < argc) fixture_plan = argv[++i];
        else return usage();
    }

    if (!raw_out.empty() && (native_plan.empty() || out.empty() || raw_out == out)) return usage();

    try {
        const Image image = Image::load(elf_path);
        const auto entries = entries_path.empty() ? std::vector<std::uint32_t>{} : read_entries(entries_path);
        const Program program = analyse(image, entries, search);
        const auto code = static_cast<std::size_t>(std::count(program.code.begin(), program.code.end(), 1u));
        std::printf("code %zu instructions (%zu KiB), functions %zu, entries %zu, rejected seeds %zu\n",
                    code, code * 4 / 1024, program.functions.size(), program.entries.size(), program.rejected.size());
        if (!program.indexed_tables.empty())
            std::printf("proved %zu indexed jump tables\n", program.indexed_tables.size());
        if (stats) {
            std::map<Op, std::size_t> histogram;
            for (std::uint32_t pc = program.base; pc < program.end; pc += 4)
                if (program.is_code(pc)) ++histogram[decode(*image.word(pc), pc).op];
            for (const auto &[op, count] : histogram) std::printf("%10zu %s\n", count, name(op));
            for (const auto &[site, slots] : program.indexed_tables) {
                std::printf("indexed-table %08X", site);
                for (const auto target : slots) std::printf(" %08X", target);
                std::printf("\n");
            }
        }

        if (!out.empty()) {
            CodegenOptions options;
            if (!probes_path.empty())
                for (std::uint32_t a : read_entries(probes_path)) options.probes.insert(a);
            if (!fixture_plan.empty()) options.fixture_plan = read_fixture_plan(fixture_plan);
            // Both products consume immutable reachability. Emit the reference
            // before reading the native plan, with a fresh generator per pass.
            if (!raw_out.empty()) {
                auto reference = options;
                reference.output = raw_out;
                // Both fixture headers may coexist in the same translation unit.
                if (reference.fixture_plan) reference.fixture_plan->name += "_raw";
                generate(image, program, reference);
            }
            options.output = out;
            if (!native_plan.empty()) options.native_plan = read_native_plan(native_plan);
            generate(image, program, options);
        }
    } catch (const std::exception &error) {
        std::fprintf(stderr, "eerecomp: %s\n", error.what());
        return 1;
    }
    return 0;
}
