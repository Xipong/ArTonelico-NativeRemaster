#include "sio2.hpp"
#include "at1_native_controller.hpp"

#include "hw.hpp"
#include "iop.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include "ps2/state.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace ps2::iop::sio2 {

namespace {

constexpr std::uint8_t kDigital = 0x41, kAnalog = 0x73, kPressure = 0x79, kConfig = 0xF3;

struct Pad {
    std::uint8_t mode = kDigital;
    bool config = false;
    bool locked = false;
    std::uint8_t poll_mask[3] = {0xFF, 0xFF, 0x03};
    std::uint8_t motors[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
};

struct Dma {
    bool armed = false;
    std::uint32_t madr = 0, block_words = 0, blocks = 0;
};

constexpr auto kPageBytes=card::Image::page_bytes, kPages=card::Image::page_count, kBlockPages=card::Image::block_pages;
constexpr std::size_t kCardBytes = static_cast<std::size_t>(kPageBytes) * kPages;

struct Card {
    bool present = false;
    bool looked = false;  // the card file was looked at (once per run: a game resets the IOP several times while it boots)
    std::string file;     // the file this run reads and writes: the one given with --memcard, or the fresh card beside it
    std::string crash_file;  // where the card goes after a crash (never over `file`)
    os::FileLock owner;      // "<--memcard file>.lock", held for the whole run: no second run uses the same card
    // Set only when the previous on-disk card has a verified or newly published backup.
    std::optional<std::chrono::steady_clock::time_point> backup_time;
    card::Image data;
    std::size_t address = 0;
    std::uint8_t term = 0x55;
    // Guard the live image and its revision. Filesystem work never holds
    // this lock; the single writer owns an immutable snapshot instead.
    std::mutex lock;
    std::uint64_t revision{};
    std::atomic<bool> dirty{false};
    std::atomic<bool> write_failed{false};
    std::atomic<std::uint32_t> quiet{0};  // frames since the last change; the file is written after 50
    std::uint64_t reads = 0, writes = 0, erases = 0, reported = 0;  // pages read, pages written, blocks erased (one line at the end of the run)
    std::uint64_t file_reads = 0, file_changes = 0, file_reported = 0;
    std::mutex writer_lock;
    std::uint64_t writer_revision{};
    std::atomic<unsigned> saved_notices{};
    CardWriteReceipt writer;
    ~Card() { if(writer.valid())writer.wait(); }
};

std::uint32_t g_send3[16];
std::uint32_t g_ctrl1[4], g_ctrl2[4];
std::uint32_t g_index = 0;
std::uint32_t g_stat = 0;
std::deque<std::uint8_t> g_in, g_out;
Pad g_pads[2];
Card g_card;
Dma g_dma[2];

void no_device() { g_stat |= 0xC000u | (0x10000u << (g_index & 15u)); }

// PS2_PAD_LOG=1: what the game's pad driver asks of a controller port. Every command except the poll (0x42) is printed once
// per use with its argument bytes and the mode the pad is in afterwards, and so is the first poll after the mode changed, with
// the number of polls before it.
bool pad_log() {
    static const bool on = [] {
        const std::string value = os::env("PS2_PAD_LOG");
        return !value.empty() && value != "0";
    }();
    return on;
}

const char *pad_mode_name(std::uint8_t mode, bool config) {
    if (config) return "config mode";
    return mode == kPressure ? "analog with pressure" : mode == kAnalog ? "analog" : "digital";
}

void log_pad_command(int port, std::uint8_t cmd, const std::vector<std::uint8_t> &in, const Pad &p) {
    static std::uint64_t polls[2] = {};
    static int last_poll_mode[2] = {-1, -1};
    const int mode = p.config ? kConfig : p.mode;
    if (cmd == 0x42) {
        ++polls[port];
        if (last_poll_mode[port] == mode) return;
        last_poll_mode[port] = mode;
        std::fprintf(stderr, "[pad] frame %llu port %d poll: pad is in %s (id %02X), %llu polls so far\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                     pad_mode_name(p.mode, p.config), mode, static_cast<unsigned long long>(polls[port]));
        return;
    }
    static const char *const kNames[] = {"0x40 ?", "0x41 query poll mask", "0x42 poll", "0x43 config mode", "0x44 set mode", "0x45 query model", "0x46 query act",
                                         "0x47 query comb", "0x48 ?", "0x49 ?", "0x4A ?", "0x4B ?", "0x4C query mode", "0x4D motor mapping", "0x4E ?", "0x4F pressure mode"};
    char args[32] = {};
    for (std::size_t i = 3; i < in.size() && i < 9; ++i) std::snprintf(args + (i - 3) * 3, 4, "%02X ", in[i]);
    std::fprintf(stderr, "[pad] frame %llu port %d command %s %s-> %s%s\n", static_cast<unsigned long long>(ps2::frames_run()), port + 1,
                 cmd >= 0x40 && cmd <= 0x4F ? kNames[cmd - 0x40] : "unknown", args, pad_mode_name(p.mode, p.config), p.locked ? ", locked" : "");
}

void controller(int port, std::size_t at, std::uint32_t out_size) {
    const std::vector<std::uint8_t> in(g_in.begin(), g_in.end());
    if (port > 1 || !at1_native_controller::sample(port).connected || in.empty() || in[0] != 0x01) {
        no_device();
        return;
    }
    Pad &p = g_pads[port];
    const auto &input = at1_native_controller::sample(port);
    const std::uint8_t cmd = in.size() > 1 ? in[1] : 0;
    auto put = [&](std::size_t i, std::uint8_t v) {
        if (i < out_size) g_out[at + i] = v;
    };
    put(0, 0xFF);
    put(1, p.config ? kConfig : p.mode);
    put(2, 0x5A);
    const std::uint16_t raw = static_cast<std::uint16_t>(~input.buttons);
    auto data = [&]() {
        put(3, static_cast<std::uint8_t>(raw));
        put(4, static_cast<std::uint8_t>(raw >> 8));
        if (p.mode != kDigital) {
            put(5, input.axes[0]);
            put(6, input.axes[1]);
            put(7, input.axes[2]);
            put(8, input.axes[3]);
        }
        if (p.mode == kPressure)
            for (std::size_t i = 0; i < 12; ++i)
                put(9 + i, input.pressure(i));
    };
    switch (cmd) {
    case 0x40:
        put(3, 0); put(4, 0); put(5, 2); put(6, 0); put(7, 0); put(8, 0x5A);
        break;
    case 0x41:
        if (p.mode == kDigital) for (int i = 3; i < 9; ++i) put(static_cast<std::size_t>(i), 0);
        else { put(3, p.poll_mask[0]); put(4, p.poll_mask[1]); put(5, p.poll_mask[2]); put(6, 0); put(7, 0); put(8, 0x5A); }
        break;
    case 0x42: {
        data();
        std::uint8_t small = 0, large = 0;
        for (std::size_t i = 0; i < 6 && 3 + i < in.size(); ++i) {
            if (p.motors[i] == 0x00) small = in[3 + i] & 1u;
            if (p.motors[i] == 0x01) large = in[3 + i];
        }
        at1_native_controller::drive_motors(port, small != 0, large);
        break;
    }
    case 0x43:
        if (!p.config) data();
        else for (int i = 3; i < 9; ++i) put(static_cast<std::size_t>(i), 0);
        if (in.size() > 3) p.config = in[3] == 1;
        break;
    case 0x44:
        if (in.size() > 4) {
            p.mode = in[3] ? kAnalog : kDigital;
            p.locked = in[4] == 3;
        }
        for (int i = 3; i < 9; ++i) put(static_cast<std::size_t>(i), 0);
        break;
    case 0x45:
        put(3, 0x03); put(4, 0x02); put(5, p.mode == kDigital ? 0 : 1); put(6, 0x02); put(7, 0x01); put(8, 0x00);
        break;
    case 0x46:
        put(3, 0);
        if (in.size() > 3 && in[3] == 0) { put(4, 0x00); put(5, 0x01); put(6, 0x02); put(7, 0x00); put(8, 0x0A); }
        else { put(4, 0x00); put(5, 0x01); put(6, 0x01); put(7, 0x01); put(8, 0x14); }
        break;
    case 0x47:
        put(3, 0); put(4, 0x00); put(5, 0x02); put(6, 0x00); put(7, 0x01); put(8, 0x00);
        break;
    case 0x4C:
        put(3, 0);
        if (in.size() > 3 && in[3] == 0) { put(4, 0); put(5, 0); put(6, 0x04); put(7, 0); put(8, 0); }
        else { put(4, 0); put(5, 0); put(6, 0x07); put(7, 0); put(8, 0); }
        break;
    case 0x4D:
        for (int i = 3; i < 9; ++i) put(static_cast<std::size_t>(i), 0xFF);
        for (std::size_t i = 0; i < 6 && 3 + i < in.size(); ++i) p.motors[i] = in[3 + i];
        at1_native_controller::drive_motors(port, false, 0);
        break;
    case 0x4F:
        if (in.size() > 5) {
            p.poll_mask[0] = in[3];
            p.poll_mask[1] = in[4];
            p.poll_mask[2] = in[5];
        }
        p.mode = kPressure;
        put(3, 0); put(4, 0); put(5, 0); put(6, 0); put(7, 0); put(8, 0x5A);
        break;
    default:
        data();
        break;
    }
    if (pad_log()) log_pad_command(port, cmd, in, p);
}

std::uint8_t xor_of(const std::uint8_t *p, std::size_t n) {
    std::uint8_t v = 0;
    for (std::size_t i = 0; i < n; ++i) v ^= p[i];
    return v;
}

// "<folder>/<name>.<tag><extension>" beside a card file: gow2.ps2 -> gow2.fresh.ps2
std::string beside(const std::string &card, const char *tag) {
    const std::filesystem::path p = os::path(card);
    std::filesystem::path name = p.stem();
    name += std::string(".") + tag;
    name += p.extension();
    return os::utf8(p.parent_path() / name);
}

bool exists(const std::string &file) {
    std::error_code error;
    return std::filesystem::exists(os::path(file), error);
}

// ---- is a card whole? ----

// The three ECC bytes of 128 bytes of a page ([mymc] ps2mc_ecc.py _ecc_calculate, [mcman] McDataChecksum; scripts/mcformat.py has
// the same in Python, with the sources): column parity from 0x77 over the bits of every byte under the masks 55 33 0F / AA CC F0,
// line parity from 0x7F over the index of every byte whose bits have odd parity (~index for the first byte, index for the second).
void chunk_ecc(const std::uint8_t *chunk, std::uint8_t *ecc) {
    struct Tables {
        std::uint8_t parity[256], column[256];
    };
    static const Tables t = [] {
        Tables made{};
        static const std::uint8_t kMasks[7] = {0x55, 0x33, 0x0F, 0x00, 0xAA, 0xCC, 0xF0};
        for (int b = 0; b < 256; ++b) {
            int bits = 0;
            for (int v = b; v; v >>= 1) bits ^= v & 1;
            made.parity[b] = static_cast<std::uint8_t>(bits);
        }
        for (int b = 0; b < 256; ++b)
            for (int i = 0; i < 7; ++i) made.column[b] |= static_cast<std::uint8_t>(made.parity[b & kMasks[i]] << i);
        return made;
    }();
    std::uint8_t column = 0x77, line0 = 0x7F, line1 = 0x7F;
    for (int i = 0; i < 128; ++i) {
        column ^= t.column[chunk[i]];
        if (t.parity[chunk[i]]) {
            line0 ^= static_cast<std::uint8_t>(~i);
            line1 ^= static_cast<std::uint8_t>(i);
        }
    }
    ecc[0] = column;
    ecc[1] = line0 & 0x7F;
    ecc[2] = line1 & 0x7F;
}

// Whether 128 bytes still fit their stored ECC, allowing the one wrong bit a card repairs when it reads the page ([mymc] _ecc_check,
// [mcman] mcman_correctdata; mcformat.py ecc_verdict).
bool chunk_readable(const std::uint8_t *chunk, const std::uint8_t *stored) {
    std::uint8_t computed[3];
    chunk_ecc(chunk, computed);
    const int d0 = computed[0] ^ stored[0], d1 = computed[1] ^ stored[1], d2 = computed[2] ^ stored[2];
    if (!d0 && !d1 && !d2) return true;
    const int d3 = d1 ^ d2, d4 = ((d0 & 0x70) >> 4) ^ (d0 & 0x07);
    if (d3 == 0x7F && d4 == 0x07) return true;
    return __builtin_popcount(static_cast<unsigned>(d3)) + __builtin_popcount(static_cast<unsigned>(d4)) == 1;
}

}

// The 16 spare bytes of a page: the ECC of its four 128-byte parts, then four zero bytes (what mcman writes).
void page_ecc(const std::uint8_t *data, std::uint8_t *spare) {
    for (int i = 0; i < 4; ++i) chunk_ecc(data + i * 128, spare + i * 3);
    std::memset(spare + 12, 0, 4);
}

// What is wrong with a card image, empty when nothing is. A game reaches the card through mcman, which writes the ECC of every page
// it writes and checks it on every read; so on a whole card each page that is not erased (the last spare byte 0xFF, which mcman does
// not check either) fits its ECC, and page 0 is erased (a new card) or the superblock of a formatted 8 MB card. A file that was cut
// short and padded, filled with zeros by a power cut, or written over by something else fails here; mymc and PCSX2 cards pass.
static std::string card_page_problem(auto &&page_at,auto &&unchecked) {
    std::size_t bad = 0, first_bad = 0;
    static_assert(kPages%64==0);
    for (unsigned word=0;word<kPages/64;++word) {
        for (auto mask=unchecked(word);mask;mask&=mask-1) {
            const auto page=word*64+std::countr_zero(mask);
            const auto *p=page_at(page), *spare=p+512;
            if (spare[15]==0xff) continue;
            for (int i=0;i<4;++i) {
                if (!chunk_readable(p+i*128,spare+i*3)) {
                    if (!bad++) first_bad=page;
                    break;
                }
            }
        }
    }
    if (bad) return std::to_string(bad) + " page(s) do not fit their error-check bytes (ECC), the first is page " + std::to_string(first_bad);
    const auto *data=page_at(0);
    if (data[512 + 15] != 0xFF) {
        static const char kMagic[] = "Sony PS2 Memory Card Format ";
        const auto u16 = [&](std::size_t at) { return static_cast<unsigned>(data[at] | data[at + 1] << 8); };
        const auto u32 = [&](std::size_t at) { return u16(at) | u16(at + 2) << 16; };
        if (std::memcmp(data, kMagic, sizeof kMagic - 1) != 0) return "page 0 is neither erased nor the start of a formatted card";
        if (u16(40) != 512 || u16(42) != 2 || u16(44) != kBlockPages || u32(48) != kPages / 2) return "the superblock (page 0) does not describe an 8 MB card";
    }
    return {};
}

std::string card_problem(const std::uint8_t *data, std::size_t size) {
    if (size != kCardBytes) return "it has " + std::to_string(size) + " bytes, a card has " + std::to_string(kCardBytes);
    return card_page_problem([&](std::size_t page) {return data+page*kPageBytes;},[](unsigned) {return UINT64_MAX;});
}

namespace {

enum class CardFile { missing, empty, good, unusable, damaged };

// Reads a card file into `data` only when it is a whole card: 16384 pages of 512 bytes data + 16 bytes spare (ECC), 8650752 bytes,
// that passes card_problem; `why` says what is wrong otherwise. unusable: the file cannot be read at all (a folder, a file another
// program holds open). damaged: it was read, but is the wrong size (a raw image without the spare bytes, a bigger card, a file cut
// short) or its pages do not fit their ECC; a damaged file of the right size is still put into `data`, for a copy. empty: 0 bytes.
CardFile read_card_file(const std::string &file, std::vector<std::uint8_t> &data, std::string &why) {
    namespace fs = std::filesystem;
    const fs::path p = os::path(file);
    std::error_code error;
    const fs::file_status status = fs::status(p, error);
    if (status.type() == fs::file_type::not_found) return CardFile::missing;
    if (error) {
        why = "it cannot be looked at (" + error.message() + ")";
        return CardFile::unusable;
    }
    if (!fs::is_regular_file(status)) {
        why = "it is not a file (a folder card of another emulator?)";
        return CardFile::unusable;
    }
    const std::uintmax_t size = fs::file_size(p, error);
    if (error) {
        why = "its size cannot be read (" + error.message() + ")";
        return CardFile::unusable;
    }
    if (size == 0) return CardFile::empty;
    if (size != kCardBytes) {
        why = "it has " + std::to_string(size) + " bytes, a card file has " + std::to_string(kCardBytes) +
              (size == static_cast<std::uintmax_t>(512) * kPages ? " (a raw image without the spare ECC bytes?)" : "");
        return CardFile::damaged;
    }
    std::vector<std::uint8_t> got(kCardBytes);
    std::ifstream in(p, std::ios::binary);
    if (in) in.read(reinterpret_cast<char *>(got.data()), static_cast<std::streamsize>(kCardBytes));
    if (!in || in.gcount() != static_cast<std::streamsize>(kCardBytes)) {
        why = "it cannot be read (does another program have it open, or is it not allowed?)";
        return CardFile::unusable;
    }
    why = card_problem(got.data(), got.size());
    data.swap(got);
    return why.empty() ? CardFile::good : CardFile::damaged;
}

// ---- backups ----

// Every card file has a folder of copies beside it: "<folder>/<name>.backups/<name>_<date>_<time>.ps2" (gow2.ps2 ->
// gow2.backups/gow2_2026-11-06_20-36-07.ps2). A copy is made of the file as it is just before the runner replaces it: the first time
// on each run (so the card as it was when the game started is kept) and then at most every kBackupEvery while the game goes on
// saving. Only a file that passes card_problem is copied, a copy the same as the newest one is not made again, and the newest
// kKeepBackups are kept. A card file found damaged when a run starts is replaced by the newest good copy (load_card).
constexpr std::size_t kKeepBackups = 10;
constexpr std::chrono::minutes kBackupEvery{15};

std::filesystem::path backups_dir(const std::string &card) {
    const std::filesystem::path p = os::path(card);
    std::filesystem::path name = p.stem();
    name += ".backups";
    return p.parent_path() / name;
}

std::string now_text() {
    const std::time_t t = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &t);
#else
    localtime_r(&t, &local);
#endif
    char text[32];
    std::strftime(text, sizeof text, "%Y-%m-%d_%H-%M-%S", &local);
    return text;
}

// the backups of a card, newest first (by the time the file was written, as quick saves: the clock goes back an hour once a year)
std::vector<std::filesystem::path> list_backups(const std::string &card) {
    namespace fs = std::filesystem;
    const std::string prefix = os::utf8(os::path(card).stem()) + "_";
    std::vector<std::pair<fs::file_time_type, fs::path>> found;
    std::error_code error;
    for (fs::directory_iterator it(backups_dir(card), error), end; !error && it != end; it.increment(error)) {
        const std::string name = os::utf8(it->path().filename());
        if (name.size() <= prefix.size() + 4 || name.compare(0, prefix.size(), prefix) != 0 || name.compare(name.size() - 4, 4, ".ps2") != 0) continue;
        std::error_code time_error;
        found.emplace_back(fs::last_write_time(it->path(), time_error), it->path());
    }
    std::sort(found.begin(), found.end(), [](const auto &a, const auto &b) { return a.first != b.first ? a.first > b.first : a.second > b.second; });
    std::vector<fs::path> paths;
    for (auto &entry : found) paths.push_back(std::move(entry.second));
    return paths;
}

// Copies the card file as it is now into its backups folder (see above). `must`: whatever the time since the last copy (the card
// about to be written fails the check, so the file there may be the last whole card). Called with the card lock held, before the
// file is replaced. A false result means the existing card could not be inspected or preserved.
bool back_up(Card &c, bool must) {
    namespace fs = std::filesystem;
    const auto now = std::chrono::steady_clock::now();
    if (!must && c.backup_time && now - *c.backup_time < kBackupEvery) return true;
    std::vector<std::uint8_t> current;
    std::string why;
    const CardFile file = read_card_file(c.file, current, why);
    if (file != CardFile::good) return file != CardFile::unusable;
    const std::vector<fs::path> earlier = list_backups(c.file);
    if (!earlier.empty()) {
        std::vector<std::uint8_t> newest;
        if (read_card_file(os::utf8(earlier.front()), newest, why) == CardFile::good && newest == current) {
            c.backup_time = now;
            return true;
        }
    }
    const fs::path dir = backups_dir(c.file);
    std::error_code error;
    fs::create_directories(dir, error);
    const std::string base = os::utf8(os::path(c.file).stem()) + "_" + now_text();
    fs::path target = dir / os::path(base + ".ps2");
    for (int n = 2; fs::exists(target, error) && n < 100; ++n) target = dir / os::path(base + "_" + std::to_string(n) + ".ps2");
    if (!os::replace_file(os::utf8(target), current.data(), current.size(), &why)) {
        static bool complained = false;
        if (!complained) std::fprintf(stderr, "[mc] warning: no backup of the card was made: %s\n", why.c_str());
        complained = true;
        return false;
    }
    c.backup_time = now;
    std::fprintf(stderr, "[mc] backup of the card file before it is replaced: %s\n", os::utf8(target).c_str());
    const std::vector<fs::path> all = list_backups(c.file);
    for (std::size_t i = kKeepBackups; i < all.size(); ++i) fs::remove(all[i], error);
    return true;
}

// Keep the original name reachable until the restored card is atomically published.
// A second recovery within a second must not overwrite an earlier player's image.
// Prefer a second name for the existing file; FAT volumes need a durable copy instead.
std::string keep_damaged(const std::string &named, std::string &why) {
    namespace fs = std::filesystem;
    const fs::path source = os::path(named);
    const std::string stamp = "damaged-" + now_text();
    std::error_code ec;
    const bool plain_source = fs::is_regular_file(fs::symlink_status(source, ec));
    for (unsigned n = 1; n <= 100; ++n) {
        const std::string tag = n == 1 ? stamp : stamp + "_" + std::to_string(n);
        const std::string aside = beside(named, tag.c_str());
        const fs::path target = os::path(aside);
        const auto status = fs::symlink_status(target, ec);
        if (fs::exists(status)) {
            if (plain_source && fs::is_regular_file(status) && fs::equivalent(source, target, ec)) return aside;
            continue;
        }
        if (plain_source) {
            fs::create_hard_link(source, target, ec);
            if (!ec) return aside;
            if (ec == std::errc::file_exists) continue;
        }
        if (fs::copy_file(source, target, fs::copy_options::none, ec)) {
            std::FILE *f = os::open(aside, "rb+");
            if (f) {
#ifdef _WIN32
                const bool synced = _commit(_fileno(f)) == 0;
#else
                const bool synced = fsync(fileno(f)) == 0;
#endif
                if (std::fclose(f) == 0 && synced) return aside;
            }
            fs::remove(target, ec);  // only our own newly copied file
            why = "cannot sync the preserved card image";
            return {};
        }
        if (ec == std::errc::file_exists) continue;
        why = ec.message();
        return {};
    }
    why = "no free name for the damaged card";
    return {};
}

// With the card lock held, mount the newest verified backup after preserving any
// damaged original. A failed disk publication keeps the original live for a later retry.
bool restore_backup(const std::string &named, bool empty, std::vector<std::uint8_t> &data) {
    std::string why;
    for (const std::filesystem::path &backup : list_backups(named)) {
        std::vector<std::uint8_t> got;
        if (read_card_file(os::utf8(backup), got, why) != CardFile::good) {
            std::fprintf(stderr, "[mc] the backup %s is damaged too (%s); trying an older one\n", os::utf8(backup).c_str(), why.c_str());
            continue;
        }
        if (!empty) {
            const std::string aside = keep_damaged(named, why);
            if (aside.empty()) {
                std::fprintf(stderr, "[mc]          It cannot be preserved (%s), so it is not replaced by a backup.\n", why.c_str());
                return false;
            }
            std::fprintf(stderr, "[mc]          The damaged file is kept as %s.\n", aside.c_str());
        }
        if (!os::replace_file(named, got.data(), got.size(), &why))
            std::fprintf(stderr, "[mc] warning: the backup cannot be copied to %s (%s); it is used from memory and written there on the next save\n",
                         named.c_str(), why.c_str());
        std::fprintf(stderr, "[mc]          The card was restored from the backup %s.\n", os::utf8(backup).c_str());
        data.swap(got);
        return true;
    }
    return false;
}

// The fixed 8 MB PS2 filesystem layout documented in scripts/mcformat.py ([mymc] format and [ps2sdk mcman] mcman_format2).
// Only the superblock, indirect FAT, FAT and two root directory entries are written. All other pages (including both
// backup blocks) are erased. This builds a new image in memory; it never takes existing card data as input.
std::vector<std::uint8_t> formatted_pc_card() {
    constexpr unsigned first_ifc = 8, first_fat = 9, root = 41;
    constexpr unsigned backup1 = 1023, backup2 = 1022, alloc_end = backup2 * (kBlockPages / 2) - root;
    std::vector<std::uint8_t> image(kCardBytes, 0xFF);
    const auto page = [&](unsigned n) { return image.data() + n * kPageBytes; };
    const auto le16 = [](std::uint8_t *p, unsigned value) { p[0] = value & 0xFF; p[1] = value >> 8; };
    const auto le32 = [&](std::uint8_t *p, std::uint32_t value) { le16(p, value & 0xFFFF); le16(p + 2, value >> 16); };

    auto *super = page(0);
    std::memset(super, 0, 512);
    constexpr char version[] = "Sony PS2 Memory Card Format 1.2.0.0";
    std::memcpy(super, version, sizeof version - 1);
    le16(super + 40, 512);
    le16(super + 42, 2);
    le16(super + 44, kBlockPages);
    le16(super + 46, 0xFF00);
    le32(super + 48, kPages / 2);
    le32(super + 52, root);
    le32(super + 56, alloc_end);
    le32(super + 64, backup1);
    le32(super + 68, backup2);
    le32(super + 80, first_ifc);
    std::memset(super + 208, 0xFF, 128);  // no bad blocks
    super[336] = 2;  // PS2 card
    super[337] = 0x2B;
    page_ecc(super, super + 512);

    for (unsigned cluster = first_fat; cluster < root; ++cluster)
        le32(page(first_ifc * 2) + (cluster - first_fat) * 4, cluster);
    for (unsigned index = 1; index < alloc_end; ++index)
        le32(page(first_fat * 2 + index / 128) + (index % 128) * 4, 0x7FFFFFFF);

    for (unsigned i = 0; i < 2; ++i) {
        auto *entry = page(root * 2 + i);
        std::memset(entry, 0, 512);
        le16(entry, i == 0 ? 0x8427 : 0xA426);
        le32(entry + 4, i == 0 ? 2 : 0);
        // Root metadata only, fixed 2000-01-01 00:00:00 for reproducible blank images; actual guest saves date themselves.
        for (unsigned offset : {8u, 24u}) {
            entry[offset + 4] = entry[offset + 5] = 1;
            le16(entry + offset + 6, 2000);
        }
        std::memcpy(entry + 64, i == 0 ? "." : "..", i + 1);
    }
    for (unsigned n = first_ifc * 2; n < (root + 1) * 2; ++n) page_ecc(page(n), page(n) + 512);
    return image;
}

// Even a dangling recovery link or unreadable directory is evidence against a clean install. Leave all such files to the
// existing recovery workflow. Our own abandoned staging names can be ignored, but are never reused or removed on startup.
bool no_card_history(const std::filesystem::path &card) {
    namespace fs = std::filesystem;
    std::error_code error;
    for (fs::directory_iterator it(card.parent_path(), error), end; !error && it != end; it.increment(error)) {
        std::string name = os::utf8(it->path().filename());
#ifdef _WIN32
        for (char &c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
#endif
        if (name.starts_with("card.") && name != "card.ps2.lock" && !name.starts_with("card.ps2.pc-init-")) return false;
    }
    return !error;
}

// A card file that is there but cannot be used is never taken as a blank card: the game would offer to format it, and the
// formatted card would then be written over the file and the saves in it would be gone. When the file is damaged (the wrong size,
// pages that do not fit their ECC, or 0 bytes while backups exist) and a good backup exists, the backup takes its place and the
// damaged file is kept beside it. A damaged file of the right size with no backup is still used (a page cut in half when a run
// ended loses one save, not the card; mcman reports that page to the game), after a copy of it was put aside. Anything else that
// cannot be used is left exactly as it is, and the run uses a fresh card beside it ("<name>.fresh.ps2", loaded if an earlier run
// made it), so the game can still save. A second run with the same --memcard gets no card at all: two runs would each write their
// own card over the other's saves.
void load_card() {
    Card &c = g_card;
    if (c.present || c.looked || g_options.memcard_path.empty()) return;
    std::lock_guard<std::mutex> hold(c.lock);
    c.looked = true;
    const std::string &named = g_options.memcard_path;
    const std::string fresh = beside(named, "fresh");
    bool pc_default = false;
    const auto target = os::path(named);
    pc_default = os::env("PS2_PC_DEFAULT_CARD") == "1" && !g_options.user_data_dir.empty() && target.is_absolute() &&
                 target == os::path(g_options.user_data_dir) / "card.ps2";
    if (pc_default && (!os::path_without_links(target) || !os::path_without_links(os::path(named + ".lock")))) {
        std::fprintf(stderr, "[mc] default PC card or lock path cannot be used safely; no card is mounted: %s\n", named.c_str());
        return;
    }
    bool busy = false;
    std::string why;
    if (!c.owner.take(named + ".lock", busy, why, pc_default)) {
        if (busy) {
            std::fprintf(stderr, "[mc] warning: another copy of the game is running with the memory card %s.\n", named.c_str());
            std::fprintf(stderr, "[mc]          Two runs would write their saves over each other's, so this run has no card in slot 1.\n");
            return;
        }
        if (pc_default) {
            std::fprintf(stderr, "[mc] cannot lock the default PC card; no card is mounted: %s (%s)\n", named.c_str(), why.c_str());
            return;
        }
        std::fprintf(stderr, "[mc] note: cannot make the lock file %s.lock (%s); the card is used without it.\n", named.c_str(), why.c_str());
    }
    std::vector<std::uint8_t> data;
    c.file = named;
    CardFile got = read_card_file(named, data, why);
    bool damaged_mount=false;
    if (pc_default && got == CardFile::missing) {
        if (!os::path_without_links(target) || !no_card_history(target)) {
            std::fprintf(stderr, "[mc] default card is missing, but its path or neighboring card files need attention; no card is created: %s\n", named.c_str());
            return;
        }
        data = formatted_pc_card();
        if (!os::create_file_once(target, data.data(), data.size(), why)) {
            std::fprintf(stderr, "[mc] cannot safely create the default PC card; no card is mounted: %s (%s)\n", named.c_str(), why.c_str());
            return;
        }
        got = CardFile::good;
        std::fprintf(stderr, "[mc] created an empty formatted PC card: %s\n", named.c_str());
    }
    const bool has_backups = !list_backups(named).empty();
    if ((got == CardFile::damaged && (has_backups || data.size() == kCardBytes)) || (got == CardFile::empty && has_backups)) {
        std::fprintf(stderr, "[mc] warning: the memory card %s is damaged: %s.\n", named.c_str(), got == CardFile::empty ? "the file is empty" : why.c_str());
        std::vector<std::uint8_t> restored;
        if (restore_backup(named, got == CardFile::empty, restored)) {
            data.swap(restored);
            got = CardFile::good;
        } else if (got == CardFile::damaged && data.size() == kCardBytes) {
            damaged_mount=true;
            const std::string aside = keep_damaged(named, why);
            if (!aside.empty())
                std::fprintf(stderr, "[mc]          There is no good backup, so it is used as it is; a copy of it is kept as %s.\n", aside.c_str());
            else
                std::fprintf(stderr, "[mc]          There is no good backup, so it is used as it is (no copy of it could be made: %s).\n", why.c_str());
            got = CardFile::good;
        } else if (got == CardFile::empty) {
            got = CardFile::missing;
        }
    }
    if (got == CardFile::damaged) got = CardFile::unusable;  // the wrong size, and no backup to go back to
    if (got == CardFile::unusable) {
        std::fprintf(stderr, "[mc] warning: %s cannot be used as a memory card: %s.\n", named.c_str(), why.c_str());
        std::fprintf(stderr, "[mc]          It is left exactly as it is. This run uses the card %s instead, so saves go there.\n", fresh.c_str());
        c.file = fresh;
        got = read_card_file(fresh, data, why);
        if (got == CardFile::unusable || got == CardFile::damaged) {
            std::fprintf(stderr, "[mc] warning: %s cannot be used either: %s. No card is in slot 1; nothing is written.\n", fresh.c_str(), why.c_str());
            return;
        }
    } else if (exists(fresh)) {
        std::fprintf(stderr, "[mc] note: there is also %s, a card made on a run when %s could not be used; its saves are not on this card.\n", fresh.c_str(),
                     named.c_str());
    }
    c.crash_file = beside(c.file, "crash");
    if (exists(c.crash_file))
        std::fprintf(stderr, "[mc] note: %s holds the card as it was when the program crashed on an earlier run; %s is the last card written normally.\n",
                     c.crash_file.c_str(), c.file.c_str());
    if (got != CardFile::good) data.assign(kCardBytes,0xff);
    c.data=card::Image(std::move(data),!damaged_mount);
    c.present = true;
    std::fprintf(stderr, "[mc] card in slot 1: %s%s\n", c.file.c_str(), got == CardFile::good ? "" : " (new, unformatted)");
}

void memory_card(std::size_t at, std::uint32_t out_size) {
    Card &c = g_card;
    std::lock_guard<std::mutex> hold(c.lock);
    const std::vector<std::uint8_t> in(g_in.begin(), g_in.end());
    if (!c.present || in.size() < 2 || in[0] != 0x81) {
        no_device();
        return;
    }
    const std::size_t n = out_size;
    auto put = [&](std::size_t i, std::uint8_t v) {
        if (i < n) g_out[at + i] = v;
    };
    auto ack = [&](std::size_t from) {
        for (std::size_t i = from; i + 2 < n; ++i) put(i, 0x00);
        if (n >= 2) put(n - 2, 0x2B);
        if (n >= 1) put(n - 1, c.term);
    };
    const std::uint8_t cmd = in[1];
    static const bool trace = std::getenv("PS2_TRACE_MC") != nullptr;
    if (trace) std::fprintf(stderr, "[mc] cmd %02X in %zu out %zu page %zu packet %u\n", cmd, in.size(), n, c.address / kPageBytes, g_index);
    switch (cmd) {
    case 0x21: case 0x22: case 0x23: {
        const std::uint32_t page = in.size() > 5 ? static_cast<std::uint32_t>(in[2] | (in[3] << 8) | (in[4] << 16) | (in[5] << 24)) : 0u;
        c.address = static_cast<std::size_t>(std::min(page, kPages - 1)) * kPageBytes;
        if (trace) std::fprintf(stderr, "[mc] %s page %u (frame %llu)\n", cmd == 0x21 ? "erase" : cmd == 0x22 ? "write" : "read", page, static_cast<unsigned long long>(ps2::frames_run()));
        if (cmd == 0x22) ++c.writes;
        if (cmd == 0x23) ++c.reads;
        ack(2);
        break;
    }
    case 0x26: {
        const std::uint8_t spec[8] = {0x00, 0x02, kBlockPages, 0x00, 0x00, 0x40, 0x00, 0x00};
        put(2, 0x2B);
        for (std::size_t i = 0; i < 8; ++i) put(3 + i, spec[i]);
        put(11, xor_of(spec, 8));
        put(12, c.term);
        break;
    }
    case 0x27: {
        // 81 27 <new terminator> 00 00 -> the answer ends with the OLD terminator (public documentation: ps2tek, "SIO2 PS2 Memcards";
        // mcman asks again until it sees the new one, which is why either way works for it)
        const std::uint8_t old = c.term;
        if (in.size() > 2) c.term = in[2];
        ack(2);
        put(n - 1, old);
        break;
    }
    case 0x28:
        put(2, 0x2B);
        put(3, c.term);
        put(4, 0x55);
        break;
    case 0x42: {
        const std::size_t len = in.size() > 2 ? in[2] : 0;
        if (in.size()>3 && c.address<kCardBytes) {
            const auto size=std::min({len,in.size()-3,kCardBytes-c.address});
            if (size) {
                const auto first=std::min(size,card::Image::block_bytes-c.address%card::Image::block_bytes);
                auto *begin=c.data.edit_page(c.address/kPageBytes)+c.address%kPageBytes;
                // Packets contain up to 255 bytes and can cross one block boundary.
                // Detach both parts before changing either one.
                if (first<size) {
                    auto *next=c.data.edit_page((c.address+first)/kPageBytes);
                    std::copy_n(in.data()+3+first,size-first,next);
                }
                std::copy_n(in.data()+3,first,begin);
                for (auto page=c.address/kPageBytes;page<=(c.address+size-1)/kPageBytes;++page)
                    c.data.page_ecc_verified(page,false);
                c.address+=size;
            }
        }
        ++c.revision;
        c.dirty = true;
        c.quiet = 0;
        // the answer is 2B, the terminator, the filler, and the terminator again as the last byte (ps2tek; mcman only looks at the last)
        ack(2);
        put(n - 2, 0x00);
        put(2, 0x2B);
        put(3, c.term);
        break;
    }
    case 0x43: {
        const std::size_t len = in.size() > 2 ? in[2] : 0;
        std::uint8_t sum = 0;
        put(2, 0x2B);
        put(3, c.term);
        for (std::size_t i = 0; i < len; ++i) {
            const auto address=c.address;
            const std::uint8_t v=address<kCardBytes ? c.data.page(address/kPageBytes)[address%kPageBytes] : 0xff;
            if (address<kCardBytes) ++c.address;
            sum ^= v;
            put(4 + i, v);
        }
        put(4 + len, sum);
        put(5 + len, c.term);
        break;
    }
    case 0x82: {
        ++c.erases;
        const std::size_t block = c.address / (static_cast<std::size_t>(kPageBytes) * kBlockPages) * kPageBytes * kBlockPages;
        if (block<kCardBytes) {
            const auto first=block/kPageBytes;
            std::fill_n(c.data.edit_page(first),card::Image::block_bytes,0xff);
            for (unsigned i=0;i<kBlockPages;++i) c.data.page_ecc_verified(first+i,true);
        }
        ++c.revision;
        c.dirty = true;
        c.quiet = 0;
        ack(2);
        break;
    }
    default:
        ack(2);
        break;
    }
}

void process() {
    const std::uint32_t reg = g_send3[g_index & 15u];
    const std::uint32_t in_size = (reg >> 8) & 0x1FFu, out_size = (reg >> 18) & 0x1FFu;
    if (g_in.size() < in_size) return;
    const int port = static_cast<int>(reg & 3u);
    const std::size_t at = g_out.size();
    for (std::uint32_t i = 0; i < out_size; ++i) g_out.push_back(0xFF);
    if (g_index == 0) g_stat = 0x1100u;
    const std::uint32_t device = g_ctrl2[port];
    if (port == 2) memory_card(at, out_size);
    else if (device == 0x5FFFFu || device == 0x00030064u || port >= 2) no_device();
    else controller(port, at, out_size);
    g_in.clear();
    ++g_index;
}

void run_transfer() {
    Dma &in = g_dma[0], &out = g_dma[1];
    if (in.armed) {
        // A transfer by DMA starts at the first send3 entry, whatever the one before did (mcman sends a read of several packets
        // and then the next transfer without writing the control register's reset bits in between; Resident Evil 4's save failed
        // because the second transfer was read with the entries 16 to 26, so its commands and sizes did not match).
        g_index = 0;
        g_in.clear();
        for (std::uint32_t b = 0; b < in.blocks; ++b) {
            for (std::uint32_t i = 0; i < in.block_words * 4; ++i) g_in.push_back(read8(in.madr + b * in.block_words * 4 + i));
            process();
        }
        in.armed = false;
        hw::dma_done(11);
    }
    if (out.armed) {
        for (std::uint32_t b = 0; b < out.blocks && b < 16; ++b) {
            const std::uint32_t size = (g_send3[b] >> 18) & 0x1FFu;
            for (std::uint32_t i = 0; i < size && !g_out.empty(); ++i) {
                write8(out.madr + b * out.block_words * 4 + i, g_out.front());
                g_out.pop_front();
            }
        }
        out.armed = false;
        hw::dma_done(12);
    }
    hw::raise_interrupt(17);
}

}

void reset() {
    std::memset(g_send3, 0, sizeof g_send3);
    std::memset(g_ctrl1, 0, sizeof g_ctrl1);
    std::memset(g_ctrl2, 0, sizeof g_ctrl2);
    g_index = 0;
    g_stat = 0;
    g_in.clear();
    g_out.clear();
    g_pads[0] = Pad{};
    g_pads[1] = Pad{};
    for (unsigned port = 0; port < 2; ++port)
        at1_native_controller::drive_motors(port, false, 0);
    g_dma[0] = g_dma[1] = Dma{};
    load_card();
}

namespace {

// Writes the card to its file so that the file is always a whole card, the old one or the new one: the bytes go to
// "<file>.tmp", are forced to the disk, and the finished file then replaces the old one in one step (os::replace_file). A crash,
// a kill, a power cut or a full disk in the middle leaves the old card where it was (and a stray .tmp file that the next write
// overwrites). Before that, a copy of the file there goes to the card's backups folder (back_up). A card that fails the check (the
// run ends while the game is in the middle of a save, or something went wrong) is still written, since it is what the game has,
// but only after the file it replaces was copied, whatever the time since the last copy: so a whole card is never replaced by a
// broken one without a copy, and the next run finds the file damaged and goes back to that copy.
bool replace_card_image(const std::string &path,const card::Image &image) {
    return os::replace_file_from(path,[](std::FILE *file,const void *source) noexcept {
        return static_cast<const card::Image *>(source)->visit_regions([&](std::span<const std::uint8_t> bytes) {
            return std::fwrite(bytes.data(),1,bytes.size(),file)==bytes.size();
        });
    },&image);
}

bool write_card_file(Card &c,const card::Image &image,bool hurry) {
    const std::string problem=card_page_problem([&](unsigned page) {return image.page(page);},
        [&](unsigned word) {return image.unchecked_ecc(word);});
    static bool said = false;
    if (!problem.empty() && !said) std::fprintf(stderr, "[mc] warning: the card the game has now fails the check (%s); the card file is copied before it is replaced\n", problem.c_str());
    said = said || !problem.empty();
    const bool must_preserve = !problem.empty();
    if (!hurry || must_preserve) {
        const bool preserved = back_up(c, must_preserve);
        if (must_preserve && !preserved) return false;
    }
    return replace_card_image(c.file,image);
}

// The only disk writer. New mutations can proceed while this revision is
// checked, backed up and atomically published. Never mark later changes clean.
bool publish_card(Card &c,card::Image image,std::uint64_t revision,bool hurry) noexcept {
    bool saved=false;
    try {
        saved=write_card_file(c,image,hurry);
    } catch(const std::exception &error) {
        std::fprintf(stderr,"[mc] card write failed: %s\n",error.what());
    } catch(...) {
        std::fprintf(stderr,"[mc] card write failed\n");
    }
    {
        std::lock_guard hold(c.lock);
        c.write_failed.store(!saved,std::memory_order_release);
        if(saved && c.revision==revision)c.dirty=false;
        if(!saved)c.quiet=0;
    }
    if(saved) {
        std::fprintf(stderr,"[mc] card file written: %s\n",c.file.c_str());
        ++c.saved_notices;
    } else {
        static bool complained=false;
        if(!complained)std::fprintf(stderr,"[mc] cannot write %s (the card stays in memory and is tried again)\n",c.file.c_str());
        complained=true;
    }
    return saved;
}

bool acquire_card_lock(std::unique_lock<std::mutex> &lock,bool wait,bool hurry) {
    if(!wait)return lock.try_lock();
    if(!hurry) {lock.lock();return true;}
    for(unsigned n=0;n<100;++n) {
        if(lock.try_lock())return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

bool write_ready(const CardWriteReceipt &write,bool wait,bool hurry) {
    if(!wait)return write.wait_for(std::chrono::seconds(0))==std::future_status::ready;
    if(hurry)return write.wait_for(std::chrono::milliseconds(500))==std::future_status::ready;
    write.wait();return true;
}

CardPersistence persist_card(CardWriteReceipt &receipt,bool wait,bool hurry=false) {
    auto &c=g_card;
    for(;;) {
        if(receipt.valid()) {
            if(!write_ready(receipt,wait,hurry))return CardPersistence::pending;
            return receipt.get()?CardPersistence::saved:CardPersistence::failed;
        }
        CardWriteReceipt earlier;
        {
            std::unique_lock serial(c.writer_lock,std::defer_lock);
            if(!acquire_card_lock(serial,wait,hurry))return CardPersistence::pending;
            std::unique_lock hold(c.lock,std::defer_lock);
            if(!acquire_card_lock(hold,wait,hurry))return CardPersistence::pending;
            if(!c.present || c.file.empty()) {
                c.write_failed.store(true,std::memory_order_release);
                return CardPersistence::failed;
            }
            if(c.writer.valid() && !write_ready(c.writer,false,false)) {
                if(c.writer_revision==c.revision)receipt=c.writer;
                else earlier=c.writer;
            } else if(!c.dirty) {
                return CardPersistence::saved;
            } else {
                // Capture only under the image lock; no ECC, backup or
                // filesystem operations run in the EE/VBlank owner.
                try {
                    auto image=c.data;
                    const auto revision=c.revision;
                    c.writer_revision=revision;
                    c.writer=std::async(std::launch::async,[image=std::move(image),revision,hurry]() mutable {
                        return publish_card(g_card,std::move(image),revision,hurry);
                    }).share();
                    receipt=c.writer;
                    c.quiet=0;
                } catch(...) {
                    c.quiet=0;
                    c.write_failed.store(true,std::memory_order_release);
                    std::fprintf(stderr,"[mc] unable to queue card write\n");
                    return CardPersistence::failed;
                }
            }
        }
        // Never start a second publication over an older in-flight image.
        // Wait only on an explicit blocking request or final shutdown.
        if(earlier.valid() && !write_ready(earlier,wait,hurry))return CardPersistence::pending;
    }
}

// Notify on the caller's thread, not from filesystem work.
void deliver_card_notices() {
    const auto saved=g_card.saved_notices.exchange(0);
    if(g_options.on_memcard_saved)for(unsigned i=0;i<saved;++i)g_options.on_memcard_saved();
}

}

CardPersistence poll_card_persistence(CardWriteReceipt &receipt,bool wait) {
    const auto status=persist_card(receipt,wait);
    deliver_card_notices();
    return status;
}

// Low-level card packets retain the quiet-frame policy. VBlank only queues
// the image and never waits on the filesystem.
void flush_cards() {
    deliver_card_notices();
    Card &c=g_card;
    if(!c.dirty || c.quiet.fetch_add(1)+1<50)return;
    CardWriteReceipt receipt;
    (void)persist_card(receipt,false);
}

// Normal shutdown joins the current publication and persists later changes.
// A console close retains the original bounded lock-wait behavior.
bool flush_cards_now(bool hurry) {
    Card &c = g_card;
    bool saved=true;
    // Even if the worker has just cleared dirty, join its completion before
    // delivering the final notice or releasing the mounted card.
    if(c.present) do {
        CardWriteReceipt receipt;
        const auto status=persist_card(receipt,true,hurry);
        if(status!=CardPersistence::saved) {
            saved=false;
            if(status==CardPersistence::pending)
                std::fprintf(stderr,"[mc] card writer is busy; keeping the last whole card\n");
            break;
        }
    } while(c.dirty);
    if(hurry)return saved && !c.dirty.load(std::memory_order_acquire);
    deliver_card_notices();
    std::lock_guard hold(c.lock);
    const std::uint64_t used = c.reads + c.writes + c.erases;
    if (!hurry && used != c.reported) {  // what the game did with the card, so a log tells at a glance whether it ever saved
        c.reported = used;
        std::fprintf(stderr, "[mc] card use so far: %llu page reads, %llu page writes, %llu block erases\n", static_cast<unsigned long long>(c.reads),
                     static_cast<unsigned long long>(c.writes), static_cast<unsigned long long>(c.erases));
    }
    const auto files = c.file_reads + c.file_changes;
    if (!hurry && files != c.file_reported) {
        c.file_reported = files;
        std::fprintf(stderr, "[mc] native card use so far: %llu file reads, %llu file changes\n",
                     static_cast<unsigned long long>(c.file_reads), static_cast<unsigned long long>(c.file_changes));
    }
    return saved && !c.dirty.load(std::memory_order_acquire);
}

bool card_write_failed() noexcept { return g_card.write_failed.load(std::memory_order_acquire); }

// After a crash. The card file is written 50 frames (under a second) after the game's last card write, so a card that changed
// since then may be half of a save, or damaged along with the rest of the program's memory: it never goes over the card file,
// which keeps the last whole card. It goes to "<name>.crash.ps2" beside it instead, which a player can try (copy it over the
// card file) if the newest save is missing. The card lock is waited for only a moment (the crashed thread may hold it, in the
// middle of a page), and nothing is written without it. Nothing is printed here (the crashed thread may hold the lock of stderr):
// returns 0 when the card had not changed, 1 when the copy was written (`where` is its name), 2 when the card was busy, 3 when
// the copy could not be written.
int save_card_after_crash(const char **where) {
    Card &c = g_card;
    if (!c.present || !c.dirty || c.crash_file.empty()) return 0;
    std::unique_lock<std::mutex> hold(c.lock, std::defer_lock);
    for (int i = 0; i < 100 && !hold.try_lock(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (!hold.owns_lock()) return 2;
    if (!replace_card_image(c.crash_file,c.data)) return 3;
    if (where) *where = c.crash_file.c_str();
    return 1;
}

bool card_differs(std::span<const std::uint8_t> saved) {
    const std::lock_guard hold(g_card.lock);
    if (!g_card.present) return false;
    if (saved.size()!=kCardBytes) return true;
    return !g_card.data.visit_regions([&](std::span<const std::uint8_t> bytes) {
        const bool same=std::ranges::equal(bytes,saved.first(bytes.size()));
        saved=saved.subspan(bytes.size());
        return same;
    });
}

// A copy of the card as the game sees it now: the file is written 50 frames after a change, so it can be behind. With wait false the
// card is given up after a moment when a card command holds it (the report of a hanging game must not hang too).
bool card_image(std::vector<std::uint8_t> &out, bool wait) {
    Card &c = g_card;
    if (!c.present) return false;
    std::unique_lock<std::mutex> hold(c.lock, std::defer_lock);
    if (wait) hold.lock();
    else
        for (int i = 0; i < 40 && !hold.try_lock(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    if (!hold.owns_lock()) return false;
    out.resize(kCardBytes);
    auto position=out.begin();
    c.data.visit_regions([&](std::span<const std::uint8_t> bytes) {
        position=std::copy(bytes.begin(),bytes.end(),position);
        return true;
    });
    return true;
}

namespace {

card::Timestamp card_timestamp() {
    const auto now = static_cast<std::time_t>(rtc_seconds() + 9 * 3600);
    std::tm date{};
#ifdef _WIN32
    gmtime_s(&date, &now);
#else
    gmtime_r(&now, &date);
#endif
    const unsigned year = date.tm_year + 1900;
    return {0, static_cast<std::uint8_t>(date.tm_sec), static_cast<std::uint8_t>(date.tm_min),
            static_cast<std::uint8_t>(date.tm_hour), static_cast<std::uint8_t>(date.tm_mday),
            static_cast<std::uint8_t>(date.tm_mon + 1), static_cast<std::uint8_t>(year),
            static_cast<std::uint8_t>(year >> 8)};
}

void card_changed(card::Status status) {
    if (status != card::Status::ok) return;
    ++g_card.file_changes;
    ++g_card.revision;
    g_card.quiet = 0;
    g_card.dirty = true;
}

}

card::Result card_capacity() {
    std::lock_guard hold(g_card.lock);
    return card::free_clusters(g_card.data);
}

card::Result list_card_files(std::string_view pattern, std::size_t skip, std::span<card::Entry> entries) {
    std::lock_guard hold(g_card.lock);
    return card::list(g_card.data, pattern, skip, entries);
}

card::Result count_card_files(std::string_view pattern, std::size_t skip) {
    std::lock_guard hold(g_card.lock);
    return card::count(g_card.data, pattern, skip);
}

card::Status stat_card_file(std::string_view path, card::Entry &entry) {
    std::lock_guard hold(g_card.lock);
    return card::stat(g_card.data, path, entry);
}

card::Result read_card_data(std::string_view path, std::size_t offset, std::span<std::uint8_t> destination) {
    std::lock_guard hold(g_card.lock);
    const auto result = card::read(g_card.data, path, offset, destination);
    if (result.status == card::Status::ok) ++g_card.file_reads;
    return result;
}

card::Result write_card_data(std::string_view path, std::size_t offset, std::span<const std::uint8_t> source) {
    std::lock_guard hold(g_card.lock);
    const auto result = card::write(g_card.data, path, offset, source, card_timestamp());
    card_changed(result.status);
    return result;
}

card::Status create_card_file(std::string_view path) {
    std::lock_guard hold(g_card.lock);
    const auto status = card::create(g_card.data, path, card_timestamp());
    card_changed(status);
    return status;
}

card::Status create_card_directory(std::string_view path) {
    std::lock_guard hold(g_card.lock);
    const auto status = card::mkdir(g_card.data, path, card_timestamp());
    card_changed(status);
    return status;
}

card::Status set_card_directory_mode(std::string_view path, std::uint16_t mode) {
    std::lock_guard hold(g_card.lock);
    const auto status = card::set_directory_mode(g_card.data, path, mode);
    card_changed(status);
    return status;
}

card::Status delete_card_entry(std::string_view path) {
    std::lock_guard hold(g_card.lock);
    const auto status = card::erase(g_card.data, path, card_timestamp());
    card_changed(status);
    return status;
}

card::Status format_card(bool formatted) {
    std::lock_guard hold(g_card.lock);
    if (!g_card.present) return card::Status::absent;
    g_card.data=card::Image(formatted ? formatted_pc_card() : std::vector<std::uint8_t>(kCardBytes,0xff),true);
    card_changed(card::Status::ok);
    return card::Status::ok;
}

std::uint32_t read(std::uint32_t a) {
    if (a >= 0x1F808200u && a < 0x1F808240u) return g_send3[(a - 0x1F808200u) / 4];
    if (a >= 0x1F808240u && a < 0x1F808260u) {
        const std::uint32_t port = (a - 0x1F808240u) / 8;
        return (a & 4u) ? g_ctrl2[port] : g_ctrl1[port];
    }
    switch (a) {
    case 0x1F808264u: {
        if (g_out.empty()) return 0xFF;
        const std::uint8_t v = g_out.front();
        g_out.pop_front();
        return v;
    }
    case 0x1F808268u: return 0;
    case 0x1F80826Cu: return g_stat;
    case 0x1F808270u: return 0xF;
    case 0x1F808274u: return 0;
    default: return 0;
    }
}

void write(std::uint32_t a, std::uint32_t v) {
    if (a >= 0x1F808200u && a < 0x1F808240u) { g_send3[(a - 0x1F808200u) / 4] = v; return; }
    if (a >= 0x1F808240u && a < 0x1F808260u) {
        const std::uint32_t port = (a - 0x1F808240u) / 8;
        if (a & 4u) g_ctrl2[port] = v;
        else g_ctrl1[port] = v;
        return;
    }
    switch (a) {
    case 0x1F808260u:
        g_in.push_back(static_cast<std::uint8_t>(v));
        process();
        break;
    case 0x1F808268u:
        if ((v & 0xCu) == 0xCu) {
            g_index = 0;
            g_in.clear();
            g_out.clear();
        }
        if (v & 1u) run_transfer();
        break;
    default:
        break;
    }
}

void arm_dma(int channel, std::uint32_t madr, std::uint32_t block_words, std::uint32_t blocks) {
    Dma &d = g_dma[channel == 11 ? 0 : 1];
    d.armed = true;
    d.madr = madr;
    d.block_words = block_words;
    d.blocks = blocks;
}


}

namespace ps2::iop::sio2 {

void state(ps2::state::Stream &s) {
    s.tag("sio2");
    s.pod(g_send3);
    s.pod(g_ctrl1);
    s.pod(g_ctrl2);
    s.pod(g_index);
    s.pod(g_stat);
    s.deque(g_in);
    s.deque(g_out);
    s.pod(g_pads);
    if (s.loading()) at1_native_controller::neutralize_ports();
    s.pod(g_dma);
    s.size(g_card.address);
    s.pod(g_card.term);
}

}

namespace ps2 {

// Writes the memory card file if the game changed the card since it was last written. The host calls this wherever the game can end
// (after the emulation returns, when the window is closed, on Ctrl+C or a crash with hurry set) so that a save is never lost.
bool flush_memory_card(bool hurry) { return iop::sio2::flush_cards_now(hurry); }
bool memory_card_write_failed() noexcept { return iop::sio2::card_write_failed(); }

bool memory_card_image(std::vector<std::uint8_t> &out, bool wait) { return iop::sio2::card_image(out, wait); }

// The crash path of the host (host/main.cpp declares it; see save_card_after_crash above for what it does and returns).
int save_memory_card_after_crash(const char **where) { return iop::sio2::save_card_after_crash(where); }

}
