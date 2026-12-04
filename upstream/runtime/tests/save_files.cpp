// No game data: checks that the memory card file and save states are never lost. A card file that is there but cannot be used
// (too short, too long, a folder, held open by another program) must stay byte for byte as it was, and the run uses a fresh card
// beside it; a write that is cut off right before its final rename (as a crash there would) must leave the old file whole; after a
// crash the newest card goes beside the card file, never over it. A card is checked when it is loaded (the ECC of every page): a
// damaged one is replaced by the newest good backup and kept aside, the backups are made and pruned, and a second run cannot use a
// card that a run holds. Each card case runs this program again as a child process, since the card is loaded once per run. Build: ninja ps2savetest, run build/.../ps2savetest [work folder] (prints "save files: 0 failed").
#include "iop/sio2.hpp"
#include "ps2/os.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <thread>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <share.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace ps2::os {
static bool cut_before_publish = false;
void cut_before_publish_for_test() {
    if (cut_before_publish) std::_Exit(3);
}
}

namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

constexpr std::size_t kCardBytes = 16384 * 528, kMarkerAt = 4000 * 528;
constexpr char kMarker[] = "AT1 card data written through SIO2";

#ifdef _WIN32
constexpr bool g_windows = true;  // the lock file is deleted when the run ends (elsewhere an empty one stays, unlocked)
#else
constexpr bool g_windows = false;
#endif

int failed = 0, checks = 0;
void check(bool ok, const std::string &message) {
    ++checks;
    if (!ok) {
        ++failed;
        std::fprintf(stderr, "FAIL: %s\n", message.c_str());
    }
}

Bytes read_file(const fs::path &p) {
    std::ifstream in(p, std::ios::binary);
    return Bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}
void write_file(const fs::path &p, const Bytes &data) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
}
Bytes pattern(std::size_t size, unsigned seed) {
    Bytes b(size);
    for (std::size_t i = 0; i < size; ++i) b[i] = static_cast<std::uint8_t>((i * 31 + seed * 7 + (i >> 9)) & 0xFF);
    return b;
}
// A card that passes the check of sio2.cpp, different for each seed: page 0 the superblock of a formatted 8 MB card, pages 1 to
// 200 and the marker page 4000 data, every one with the ECC mcman writes; the rest erased (0xFF), as on a card a game formatted
// and saved on.
Bytes valid_card(unsigned seed) {
    Bytes card(kCardBytes, 0xFF);
    const Bytes data = pattern(201 * 512, seed);
    for (std::size_t page = 0; page <= 201; ++page) {
        std::uint8_t *p = card.data() + (page == 201 ? kMarkerAt : page * 528);
        std::memcpy(p, data.data() + (page == 201 ? 1 : page) * 512, 512);
        if (page == 0) {
            const char magic[] = "Sony PS2 Memory Card Format 1.2.0.0";
            std::memcpy(p, magic, sizeof magic);
            const std::uint8_t sizes[12] = {0x00, 0x02, 2, 0, 16, 0, 0, 0xFF, 0x00, 0x20, 0x00, 0x00};  // page 512, 2 per cluster, 16 per block, 8192 clusters
            std::memcpy(p + 40, sizes, sizeof sizes);
        }
        ps2::iop::sio2::page_ecc(p, p + 512);
    }
    return card;
}
bool has_marker(const Bytes &card) {
    return card.size() == kCardBytes && std::memcmp(card.data() + kMarkerAt, kMarker, sizeof kMarker - 1) == 0;
}
// the card with the marker page (data and ECC) put back to what it was: equal to `before` when only the marker changed
bool same_but_marker(Bytes card, const Bytes &before) {
    if (card.size() != before.size() || card.size() < kMarkerAt + 528) return false;
    std::memcpy(card.data() + kMarkerAt, before.data() + kMarkerAt, 528);
    return card == before;
}
bool whole(const Bytes &card) { return ps2::iop::sio2::card_problem(card.data(), card.size()).empty(); }
// the files in a folder whose names start with `prefix`, by name
std::vector<fs::path> files_starting(const fs::path &dir, const std::string &prefix) {
    std::vector<fs::path> found;
    std::error_code error;
    for (fs::directory_iterator it(dir, error), end; !error && it != end; it.increment(error))
        if (it->path().filename().string().rfind(prefix, 0) == 0) found.push_back(it->path());
    std::sort(found.begin(), found.end());
    return found;
}

std::string g_self;

// runs this program as a child with the mode and the path; returns its exit code
int child(const char *mode, const fs::path &p) {
    const std::string where = p.string();
#ifdef _WIN32
    const std::string self = "\"" + g_self + "\"", quoted = "\"" + where + "\"";  // _spawnv joins the arguments with spaces
    const char *args[] = {self.c_str(), mode, quoted.c_str(), nullptr};
    std::fflush(nullptr);
    return static_cast<int>(_spawnv(_P_WAIT, g_self.c_str(), args));
#else
    std::fflush(nullptr);
    const pid_t pid = fork();
    if (pid == 0) {
        execl(g_self.c_str(), g_self.c_str(), mode, where.c_str(), static_cast<char *>(nullptr));
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
#endif
}

// Guest-side filesystem observer using the actual SIO2 card packets, not card_image() or a raw image patch. It walks the
// superblock, indirect FAT, FAT and directory, appends a file to the initially empty root, and follows the links on readback.
Bytes card_packet(Bytes in, unsigned output) {
    using ps2::iop::sio2::write;
    write(0x1F808268, 0xC);
    write(0x1F808200, 2 | (static_cast<unsigned>(in.size()) << 8) | (output << 18));
    for (auto byte : in) write(0x1F808260, byte);
    Bytes out(output);
    for (auto &byte : out) byte = ps2::iop::sio2::read(0x1F808264);
    const auto ack = in[1] == 0x22 || in[1] == 0x23 ? output - 2 : 2;
    if (out[ack] != 0x2B || out.back() != 0x55) throw std::runtime_error("SIO2: no memory card acknowledgment");
    return out;
}

Bytes card_page(unsigned page, Bytes bytes = {}, bool damage_ecc = false) {
    if (page >= 16384) throw std::runtime_error("page out of range");
    const bool writing = !bytes.empty();
    card_packet({0x81, static_cast<std::uint8_t>(writing ? 0x22 : 0x23), static_cast<std::uint8_t>(page),
                 static_cast<std::uint8_t>(page >> 8), 0, 0, 0, 0, 0}, 9);
    if (writing) {
        bytes.resize(528);
        ps2::iop::sio2::page_ecc(bytes.data(), bytes.data() + 512);
        // Deterministically uncorrectable. Merely changing the marker while
        // keeping old ECC can accidentally produce the same parity.
        if (damage_ecc) { bytes[512] ^= 1; bytes[513] ^= 1; }
    }
    for (unsigned pos = 0; pos < 528; pos += 128) {
        const auto n = static_cast<std::uint8_t>(std::min(128u, 528 - pos));
        if (writing) {
            Bytes in{0x81, 0x42, n};
            in.insert(in.end(), bytes.begin() + pos, bytes.begin() + pos + n);
            std::uint8_t sum = 0;
            for (unsigned i = pos; i < pos + n; ++i) sum ^= bytes[i];
            in.insert(in.end(), {sum, 0, 0});
            card_packet(std::move(in), n + 6);
        } else {
            const Bytes out = card_packet({0x81, 0x43, n}, n + 6);
            std::uint8_t sum = 0;
            for (unsigned i = 0; i < n; ++i) sum ^= out[4 + i];
            if (sum != out[4 + n]) throw std::runtime_error("SIO2: wrong read checksum");
            bytes.insert(bytes.end(), out.begin() + 4, out.begin() + 4 + n);
        }
    }
    bytes.resize(512);
    return bytes;
}

bool card_fs(bool save) {
    const auto word = [](const Bytes &p, unsigned at) {
        std::uint32_t w = 0;
        for (unsigned i = 0; i < 4; ++i) w |= static_cast<std::uint32_t>(p.at(at + i)) << (8 * i);
        return w;
    };
    const auto put = [](Bytes &p, unsigned at, std::uint32_t w) {
        for (unsigned i = 0; i < 4; ++i) p.at(at + i) = static_cast<std::uint8_t>(w >> (8 * i));
    };
    const Bytes super = card_page(0);
    if (std::memcmp(super.data(), "Sony PS2 Memory Card Format ", 28) || word(super, 40) != 0x00020200) return false;
    const unsigned alloc = word(super, 52), root = word(super, 60), end = word(super, 56);
    if (alloc >= 8192 || end < 3 || end > 8192 - alloc || root >= 128) return false;
    const unsigned indirect = word(super, 80);
    if (!indirect || indirect >= alloc) return false;
    const unsigned fat_cluster = word(card_page(2 * indirect), 0);
    if (!fat_cluster || fat_cluster >= alloc) return false;
    const unsigned fat = 2 * fat_cluster;
    Bytes entries = card_page(fat), dot = card_page(2 * (alloc + root));
    const Bytes payload = pattern(512, 77);
    constexpr char name[] = "PC-SAVE-TEST";
    if (save) {
        if (word(dot, 4) != 2 || word(entries, 4 * root) != 0xFFFFFFFF) return false;
        unsigned free[2] = {}, count = 0;
        for (unsigned i = 0; i < std::min(end, 128u) && count < 2; ++i)
            if (word(entries, i * 4) == 0x7FFFFFFF) free[count++] = i;
        if (count != 2) return false;
        Bytes file(512, 0);
        put(file, 0, 0x8497);  // exists, regular file, read/write/execute
        put(file, 4, static_cast<std::uint32_t>(payload.size()));
        put(file, 16, free[1]);
        std::memcpy(file.data() + 64, name, sizeof name);
        put(dot, 4, 3);
        put(entries, 4 * root, 0x80000000 | free[0]);
        for (unsigned n : free) put(entries, 4 * n, 0xFFFFFFFF);
        card_page(fat, entries);
        card_page(2 * (alloc + root), dot);
        card_page(2 * (alloc + free[0]), file);
        card_page(2 * (alloc + free[1]), payload);
        ps2::flush_memory_card(false);
        return true;
    }
    const std::uint32_t next = word(entries, 4 * root);
    if (word(dot, 4) != 3 || !(next & 0x80000000) || (next & 0x7FFFFFFF) >= std::min(end, 128u)) return false;
    const Bytes file = card_page(2 * (alloc + (next & 0x7FFFFFFF)));
    const unsigned cluster = word(file, 16);
    return (word(file, 0) & 0x8010) == 0x8010 && word(file, 4) == payload.size() &&
           !std::memcmp(file.data() + 64, name, sizeof name) && cluster < std::min(end, 128u) &&
           word(entries, 4 * cluster) == 0xFFFFFFFF && card_page(2 * (alloc + cluster)) == payload;
}

// The child mounts an isolated card and writes through the same command
// handler as the game. No test switch is needed in the player.
int run_child(const std::string &mode, const std::string &card) {
    ps2::g_options.memcard_path = card;
    ps2::os::cut_before_publish = mode == "pc-card-cut" || mode == "cut-card" || mode == "cut-file";
    if (mode.starts_with("pc-card-")) {
        ps2::g_options.game_dir = ps2::os::utf8(ps2::os::path(card).parent_path());
        ps2::os::set_env("PS2_PC_DEFAULT_CARD", mode == "pc-card-legacy" ? "0" : "1");
        ps2::iop::sio2::reset();
        Bytes image;
        const bool present = ps2::iop::sio2::card_image(image, true);
        if (mode == "pc-card-none") return present ? 1 : 0;
        if (!present) return 1;
        if (mode == "pc-card-blank" || mode == "pc-card-legacy") return image == Bytes(kCardBytes, 0xFF) ? 0 : 1;
        if (mode == "pc-card-save" || mode == "pc-card-read") {
            try { return card_fs(mode == "pc-card-save") ? 0 : 1; }
            catch (const std::exception &e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
        }
        return whole(image) && image[0] == 'S' ? 0 : 1;
    }
    if (mode == "cut-file") {
        const char text[] = "the new file";
        return ps2::os::replace_file(card, text, sizeof text - 1) ? 0 : 1;  // never returns: cut before the rename
    }
    ps2::iop::sio2::reset();
    if (mode == "no-card") {
        Bytes image;
        return ps2::iop::sio2::card_image(image, true) ? 1 : 0;
    }
    const bool retry_damaged_write = mode == "retry-raw-card";
    const auto path = ps2::os::path(card);
    const Bytes before = retry_damaged_write ? read_file(path) : Bytes{};
    try {
        auto page = card_page(4000);
        std::memcpy(page.data(), kMarker, sizeof kMarker);
        card_page(4000, std::move(page), mode == "raw-card" || retry_damaged_write);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    if (mode == "card-backup-window") {
        ps2::flush_memory_card(false);
        const Bytes first = read_file(path);
        if (!whole(first) || !has_marker(first)) return 1;
        const fs::path backups = path.parent_path() / "card.backups";
        if (fs::is_regular_file(backups)) fs::remove(backups);  // the temporary filesystem error is gone
        for (unsigned i = 1; i <= 2; ++i) {
            auto page = card_page(4000);
            page[0] = static_cast<std::uint8_t>(i);
            card_page(4000, std::move(page));
            ps2::flush_memory_card(false);
            const Bytes live = read_file(path);
            if (!whole(live) || live[kMarkerAt] != i) return 1;
        }
        const auto copies = files_starting(backups, "card_");
        return copies.size() == 1 && read_file(copies.front()) == first ? 0 : 1;
    }
    if (retry_damaged_write) {
        if (ps2::flush_memory_card(false) || !ps2::memory_card_write_failed()) return 1;
        if (read_file(path) != before || !fs::remove(path.parent_path() / "card.backups")) return 1;
        // The in-memory card must remain dirty after the refused publication.
        if (!ps2::flush_memory_card(false) || ps2::memory_card_write_failed()) return 1;
        const Bytes after = read_file(path);
        return has_marker(after) && !whole(after) ? 0 : 1;
    }
    if (mode == "quiet-card") {
        for (int frame = 0; frame < 49; ++frame) ps2::iop::sio2::flush_cards();
        if (has_marker(read_file(path))) return 1;
        ps2::iop::sio2::flush_cards();
        // No shutdown flush or additional quiet ticks may be necessary.
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(5);
        while(!has_marker(read_file(path)) && std::chrono::steady_clock::now()<deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return has_marker(read_file(path)) ? 0 : 1;
    }
    if (mode == "crash-card") return ps2::save_memory_card_after_crash(nullptr) == 1 ? 0 : 1;
    ps2::flush_memory_card(false);
    return 0;
}

fs::path g_work;
int g_case = 0;
fs::path fresh_folder() {
    const fs::path dir = g_work / ("case" + std::to_string(++g_case));
    std::error_code error;
    fs::remove_all(dir, error);
    fs::create_directories(dir);
    return dir;
}

// A card file that cannot be used stays untouched; the run uses (and writes) card.fresh.ps2 beside it.
void bad_card(const char *what, const Bytes &content) {
    const fs::path dir = fresh_folder(), card = dir / "card.ps2", fresh = dir / "card.fresh.ps2";
    write_file(card, content);
    check(child("card", card) == 0, std::string(what) + ": the run ended normally");
    check(read_file(card) == content, std::string(what) + ": the card file is byte for byte as it was");
    check(has_marker(read_file(fresh)), std::string(what) + ": the game's save went to card.fresh.ps2");
}

void card_cases() {
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        check(child("card", card) == 0 && has_marker(read_file(card)), "no card file: a new card is written");
        check(!fs::exists(dir / "card.fresh.ps2") && !fs::exists(dir / "card.ps2.tmp"), "no card file: no other file is left");
        check(!fs::exists(dir / "card.ps2.lock") || !g_windows, "no card file: the lock file is gone after the run");
    }
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        const Bytes before = valid_card(1);
        write_file(card, before);
        check(child("card", card) == 0, "valid card: the run ended normally");
        const Bytes after = read_file(card);
        check(has_marker(after) && same_but_marker(after, before), "valid card: only the changed page is different");
        check(!fs::exists(dir / "card.fresh.ps2"), "valid card: no fresh card is made");
    }
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        write_file(card, valid_card(91));
        check(child("quiet-card", card) == 0, "dirty card is persisted asynchronously after 50 quiet frames");
    }
    bad_card("short file", pattern(1000, 2));
    bad_card("raw image without ECC", pattern(16384 * 512, 3));
    bad_card("too long", pattern(kCardBytes + 528, 4));
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        write_file(card, Bytes());  // an empty file holds no saves: it becomes a new card
        check(child("card", card) == 0 && has_marker(read_file(card)), "empty file: a new card is written into it");
    }
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        fs::create_directories(card / "inside");
        check(child("card", card) == 0, "a folder: the run ended normally");
        check(fs::is_directory(card / "inside"), "a folder: it is still there");
        check(has_marker(read_file(dir / "card.fresh.ps2")), "a folder: the save went to card.fresh.ps2");
    }
    {
        // a valid card that another program holds open so that nobody else can read it (Windows), or that may not be read (others)
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        const Bytes before = valid_card(5);
        write_file(card, before);
#ifdef _WIN32
        int fd = -1;
        _wsopen_s(&fd, card.c_str(), _O_RDONLY | _O_BINARY, _SH_DENYRW, _S_IREAD);
        const bool locked = fd >= 0;
#else
        chmod(card.c_str(), 0);
        const bool locked = access(card.c_str(), R_OK) != 0;  // root may read it anyway: then the case says nothing
#endif
        if (locked) {
            check(child("card", card) == 0, "unreadable card: the run ended normally");
            check(has_marker(read_file(dir / "card.fresh.ps2")), "unreadable card: the save went to card.fresh.ps2");
        }
#ifdef _WIN32
        if (fd >= 0) _close(fd);
#else
        chmod(card.c_str(), 0644);
#endif
        check(!locked || read_file(card) == before, "unreadable card: the card file is byte for byte as it was");
        if (!locked) std::fprintf(stderr, "note: the unreadable-card case was left out (the file could still be read)\n");
    }
    {
        // a fresh card made by an earlier run is loaded and kept, while the bad card file stays as it is
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", fresh = dir / "card.fresh.ps2";
        const Bytes bad = pattern(1000, 6), earlier = valid_card(7);
        write_file(card, bad);
        write_file(fresh, earlier);
        check(child("card", card) == 0, "earlier fresh card: the run ended normally");
        check(read_file(card) == bad, "earlier fresh card: the bad card file is as it was");
        const Bytes after = read_file(fresh);
        check(has_marker(after) && same_but_marker(after, earlier), "earlier fresh card: it was loaded and only the changed page is different");
    }
    {
        // both unusable: no card in the slot, nothing is written
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", fresh = dir / "card.fresh.ps2";
        const Bytes bad = pattern(1000, 8), bad_fresh = pattern(2000, 9);
        write_file(card, bad);
        write_file(fresh, bad_fresh);
        check(child("no-card", card) == 0, "both unusable: no card is mounted");
        check(read_file(card) == bad && read_file(fresh) == bad_fresh, "both unusable: neither file was changed");
    }
    {
        // the card write is cut off right before the rename: the old card is whole
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        const Bytes before = valid_card(10);
        write_file(card, before);
        check(child("cut-card", card) == 3, "card write cut before the rename: the run was cut off there");
        check(read_file(card) == before, "card write cut before the rename: the old card file is whole");
    }
    {
        // after a crash the newest card goes to card.crash.ps2, the card file is not touched
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        const Bytes before = valid_card(11);
        write_file(card, before);
        check(child("crash-card", card) == 0, "crash: the copy was written");
        check(read_file(card) == before, "crash: the card file is byte for byte as it was");
        const Bytes copy = read_file(dir / "card.crash.ps2");
        check(has_marker(copy) && same_but_marker(copy, before), "crash: card.crash.ps2 holds the newest card");
    }
}

// A damaged card file is replaced by the newest good backup, and kept beside it as card.damaged-<time>.ps2 (an empty one has
// nothing to keep).
void damaged_case(const std::string &what, const Bytes &damage) {
    const fs::path dir = fresh_folder(), card = dir / "card.ps2", backups = dir / "card.backups";
    fs::create_directories(backups);
    const Bytes good = valid_card(60), older = valid_card(61);
    write_file(backups / "card_2000-01-01_00-00-00.ps2", older);
    fs::last_write_time(backups / "card_2000-01-01_00-00-00.ps2", fs::file_time_type::clock::now() - std::chrono::hours(2));
    write_file(backups / "card_2000-01-01_00-00-01.ps2", good);
    write_file(card, damage);
    check(child("card", card) == 0, what + ": the run ended normally");
    const Bytes now = read_file(card);
    check(has_marker(now) && same_but_marker(now, good), what + ": the card was restored from the newest backup, and the game's save is on it");
    const std::vector<fs::path> aside = files_starting(dir, "card.damaged-");
    if (damage.empty()) check(aside.empty(), what + ": nothing was kept aside");
    else check(aside.size() == 1 && read_file(aside[0]) == damage, what + ": the damaged file is kept byte for byte");
    check(!fs::exists(dir / "card.fresh.ps2"), what + ": no fresh card was needed");
}

// The check of a card, the backups and the lock.
void guard_cases() {
    for (bool blocked : {false, true}) {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        if (blocked) {
            write_file(card, valid_card(93));
            write_file(dir / "card.backups", {1});  // first backup cannot be published
        }
        check(child("card-backup-window", card) == 0, blocked ?
              "backup cooldown: first save after temporary backup failure preserves the previous card" :
              "backup cooldown: first replacement of a newly created card preserves the previous card");
    }
    {
        Bytes card = valid_card(20);
        check(whole(card), "check: a formatted card with the right ECC passes");
        check(whole(Bytes(kCardBytes, 0xFF)), "check: a blank card passes");
        check(!whole(Bytes(kCardBytes, 0x00)), "check: a card of zeros fails");
        card[5 * 528 + 100] ^= 0x10;
        check(whole(card), "check: one wrong bit in a page passes (a card repairs it)");
        card[5 * 528 + 512] ^= 0x01;  // two wrong bits in the ECC of the first 128 bytes: more than a card can repair
        card[5 * 528 + 513] ^= 0x01;
        check(!whole(card), "check: two wrong bits in a page fail");
        Bytes no_magic = valid_card(21);
        no_magic[0] = 'X';
        ps2::iop::sio2::page_ecc(no_magic.data(), no_magic.data() + 512);
        check(!whole(no_magic), "check: a page 0 that is not a superblock fails");
    }
    {
        // each run copies the card file into card.backups before it first replaces it; the same card is not copied twice
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", backups = dir / "card.backups";
        const Bytes before = valid_card(22);
        write_file(card, before);
        check(child("card", card) == 0, "backups: the first run ended normally");
        std::vector<fs::path> made = files_starting(backups, "card_");
        check(made.size() == 1 && read_file(made[0]) == before, "backups: the first run kept the card as it was");
        const Bytes after = read_file(card);
        check(child("card", card) == 0, "backups: the second run ended normally");
        made = files_starting(backups, "card_");
        check(made.size() == 2 && (read_file(made[0]) == after || read_file(made[1]) == after), "backups: the second run kept the card the first one wrote");
        check(child("card", card) == 0 && files_starting(backups, "card_").size() == 2, "backups: a card the same as the newest copy is not copied again");
        check(read_file(card) == after, "backups: the card file is the newest card");
    }
    {
        // the newest 10 copies are kept
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", backups = dir / "card.backups";
        fs::create_directories(backups);
        const auto old = fs::file_time_type::clock::now() - std::chrono::hours(48);
        for (unsigned i = 0; i < 12; ++i) {
            const fs::path copy = backups / ("card_2000-01-01_00-00-" + std::to_string(10 + i) + ".ps2");
            write_file(copy, valid_card(30 + i));
            fs::last_write_time(copy, old + std::chrono::minutes(i));
        }
        write_file(card, valid_card(50));
        check(child("card", card) == 0, "pruning: the run ended normally");
        const std::vector<fs::path> left = files_starting(backups, "card_");
        bool newest_kept = false;
        for (const fs::path &p : left) newest_kept = newest_kept || read_file(p) == valid_card(50);
        const bool oldest_gone = !fs::exists(backups / "card_2000-01-01_00-00-10.ps2") && !fs::exists(backups / "card_2000-01-01_00-00-11.ps2") &&
                                 !fs::exists(backups / "card_2000-01-01_00-00-12.ps2");
        check(left.size() == 10 && newest_kept && oldest_gone, "pruning: the newest 10 copies are kept, the oldest go");
    }
    damaged_case("card of zeros", Bytes(kCardBytes, 0x00));
    {
        Bytes cut = valid_card(62);
        std::fill(cut.begin() + 100 * 528, cut.end(), 0x00);  // the end of a file that a power cut left as zeros
        damaged_case("card zeroed from page 100", cut);
    }
    {
        const Bytes whole_card = valid_card(63);
        damaged_case("card cut short", Bytes(whole_card.begin(), whole_card.begin() + 4096 * 528));
    }
    damaged_case("empty card file", Bytes());
    {
        // the newest backup is damaged too: the one before it is used
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", backups = dir / "card.backups";
        fs::create_directories(backups);
        const Bytes good = valid_card(64);
        write_file(backups / "card_2000-01-01_00-00-00.ps2", good);
        fs::last_write_time(backups / "card_2000-01-01_00-00-00.ps2", fs::file_time_type::clock::now() - std::chrono::hours(2));
        write_file(backups / "card_2000-01-01_00-00-01.ps2", Bytes(kCardBytes, 0x00));
        write_file(card, Bytes(kCardBytes, 0x00));
        check(child("card", card) == 0 && same_but_marker(read_file(card), good), "damaged backup: the older good backup is used");
    }
    {
        // damaged, the right size, no backup: used as it is, after a copy was put aside
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        Bytes damage = valid_card(65);
        damage[7 * 528 + 512] ^= 0x01;
        damage[7 * 528 + 513] ^= 0x01;
        check(!whole(damage), "damaged, no backup: the card is damaged");
        write_file(card, damage);
        check(child("card", card) == 0, "damaged, no backup: the run ended normally");
        const std::vector<fs::path> aside = files_starting(dir, "card.damaged-");
        check(aside.size() == 1 && read_file(aside[0]) == damage, "damaged, no backup: a copy is kept as it was");
        check(same_but_marker(read_file(card), damage), "damaged, no backup: the card was used as it is (the save is on it)");
    }
    {
        // the game's card fails the check when it is written (a page cut in the middle): the file it replaces is copied first, and
        // the next run goes back to that copy
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", backups = dir / "card.backups";
        const Bytes before = valid_card(66);
        write_file(card, before);
        check(child("raw-card", card) == 0, "broken write: the run ended normally");
        const std::vector<fs::path> made = files_starting(backups, "card_");
        check(made.size() == 1 && read_file(made[0]) == before, "broken write: the whole card was copied before it was replaced");
        check(!whole(read_file(card)), "broken write: the card file holds what the game had");
        check(child("card", card) == 0 && same_but_marker(read_file(card), before), "broken write: the next run went back to the whole card");
    }
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", backups = dir / "card.backups";
        const Bytes before = valid_card(98);
        write_file(card, before);
        write_file(backups, {1});  // A regular file prevents creation of the backup directory.
        check(child("retry-raw-card", card) == 0,
              "blocked backup: preserve the whole card until the next flush can back it up");
        const std::vector<fs::path> made = files_starting(backups, "card_");
        check(made.size() == 1 && read_file(made[0]) == before,
              "backup retry: the original bytes are kept before a damaged update");
    }
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        write_file(card, valid_card(99));
        write_file(dir / "card.backups", {1});
        check(child("card", card) == 0 && has_marker(read_file(card)) && whole(read_file(card)),
              "blocked backup: a valid card update can still be published");
    }
    {
        // a run holds the card (its lock file): a second run gets no card and writes nothing
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", lock = dir / "card.ps2.lock";
        const Bytes before = valid_card(67);
        write_file(card, before);
#ifdef _WIN32
        int fd = -1;
        _wsopen_s(&fd, lock.c_str(), _O_RDWR | _O_CREAT | _O_BINARY, _SH_DENYRW, _S_IREAD | _S_IWRITE);
        const bool held = fd >= 0;
#else
        const int fd = open(lock.c_str(), O_RDWR | O_CREAT, 0644);
        const bool held = fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0;
#endif
        check(held, "lock: the test holds the lock file");
        check(child("no-card", card) == 0, "lock: the second run cannot mount the card");
        check(read_file(card) == before && !fs::exists(dir / "card.fresh.ps2") && !fs::exists(dir / "card.backups"), "lock: the second run wrote nothing");
#ifdef _WIN32
        if (fd >= 0) _close(fd);
        fs::remove(lock);
#else
        if (fd >= 0) close(fd);
#endif
        check(child("card", card) == 0 && has_marker(read_file(card)), "lock: once it is free, a run uses the card again");
    }
}

// os::replace_file, which writes save states (system.cpp save_state) and the card
void file_cases() {
    const fs::path dir = fresh_folder(), target = dir / "state.p2s";
    const Bytes before = pattern(300000, 12);
    write_file(target, before);
    check(child("cut-file", target) == 3, "state write cut before the rename: the run was cut off there");
    check(read_file(target) == before, "state write cut before the rename: the old file is whole");

    check(fs::exists(dir / "state.p2s.tmp"), "state write cut before the rename: the new bytes were in the temporary file");
    fs::remove(dir / "state.p2s.tmp");  // what the cut left; the next write would overwrite it
    fs::create_directories(dir / "state.p2s.tmp");  // the temporary file cannot be made (as on a full or read-only disk)
    const Bytes next = pattern(5000, 13);
    std::string why;
    check(!ps2::os::replace_file(target.string(), next.data(), next.size(), &why) && !why.empty(), "write that cannot start: it fails and says why");
    check(read_file(target) == before, "write that cannot start: the old file is whole");
    fs::remove_all(dir / "state.p2s.tmp");

    check(ps2::os::replace_file(target.string(), next.data(), next.size(), &why), "normal write: it succeeds");
    check(read_file(target) == next, "normal write: the new content is there");
    check(!fs::exists(dir / "state.p2s.tmp"), "normal write: no temporary file is left");
}

void pc_card_cases() {
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        check(child("pc-card-init", card) == 0 && whole(read_file(card)), "PC: new default is formatted and published on first mount");
        check(child("pc-card-save", card) == 0 && child("pc-card-read", card) == 0, "PC: SIO2 guest filesystem save, close, relaunch and read");
        const Bytes saved = read_file(card);
        check(child("pc-card-init", card) == 0 && read_file(card) == saved, "PC: mounting an existing save cannot seed over it");
    }
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", custom = dir / "custom.ps2";
        check(child("pc-card-legacy", card) == 0 && !fs::exists(card), "PC: plain --memcard behavior is unchanged");
        check(child("pc-card-blank", custom) == 0 && !fs::exists(custom), "PC: opt-in does not seed a non-default path");
        const Bytes blank(kCardBytes, 0xFF);
        write_file(card, blank);
        check(child("pc-card-blank", card) == 0 && read_file(card) == blank, "PC: existing erased card is not seeded");
        write_file(card, {});
        check(child("pc-card-blank", card) == 0 && fs::file_size(card) == 0, "PC: existing zero-byte card is not seeded");
        const Bytes good = valid_card(79);
        fs::create_directory(dir / "card.backups");
        write_file(dir / "card.backups/card_test.ps2", good);
        write_file(card, {1, 2, 3});
        check(child("pc-card-init", card) == 0 && read_file(card) == good, "PC: existing damage follows normal backup recovery");
        const auto damaged = files_starting(dir, "card.damaged-");
        check(damaged.size() == 1 && read_file(damaged.front()) == Bytes({1, 2, 3}), "PC: damaged original is kept");
    }
    for (bool cut : {false, true}) {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", stage = dir / "card.ps2.tmp";
        const Bytes damaged{4, 8, 15, 16, 23, 42}, good = valid_card(82);
        fs::create_directory(dir / "card.backups");
        write_file(dir / "card.backups/card_latest.ps2", good);
        write_file(card, damaged);
        if (cut) {
            check(child("pc-card-cut", card) == 3 && read_file(card) == damaged,
                  "PC recovery: interruption before publishing the replacement keeps the current card live");
        } else {
            fs::create_directory(stage);  // the restored card cannot be published yet
            check(child("pc-card-init", card) == 0 && read_file(card) == damaged,
                  "PC recovery: mount the good backup without removing the current card on publish failure");
            fs::remove(stage);
        }
        const auto asides = files_starting(dir, "card.damaged-");
        const Bytes earlier{9, 8, 7};
        check(asides.size() == 1 && read_file(asides.front()) == damaged &&
              ps2::os::replace_file(ps2::os::utf8(asides.front()), earlier.data(), earlier.size()),
              "PC recovery: preserve the evidence before publication");
        check(child("pc-card-init", card) == 0 && read_file(card) == good,
              "PC recovery: relaunch retries and publishes the good backup once storage is writable");
        const auto after = files_starting(dir, "card.damaged-");
        check(asides.size() == 1 && read_file(asides.front()) == earlier &&
              std::any_of(after.begin(), after.end(), [&](const auto &p){ return read_file(p) == damaged; }),
              "PC recovery: a retry cannot overwrite a different damaged archive");
    }
    for (const char *name : {"card.backups", "card.crash.ps2", "card.fresh.ps2", "card.ps2.tmp", "card.damaged-observed.ps2"}) {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", artifact = dir / name;
        const Bytes old{10, 20, 30};
        write_file(artifact, old);
        check(child("pc-card-none", card) == 0 && !fs::exists(card) && read_file(artifact) == old,
              std::string("PC: missing card + ") + name + " neither seeds nor changes recovery evidence");
    }
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2";
        ps2::os::FileLock owner;
        bool busy = false;
        std::string why;
        check(owner.take(ps2::os::utf8(dir / "card.ps2.lock"), busy, why, true) &&
              child("pc-card-none", card) == 0 && !fs::exists(card), "PC: second process cannot seed while card lock is held");
        owner.release();
        check(child("pc-card-cut", card) == 3 && !fs::exists(card), "PC: cut before publish leaves no partial default card");
        const auto staged = files_starting(dir, "card.ps2.pc-init-");
        check(staged.size() == 1 && whole(read_file(staged.front())), "PC: interrupted staging file is whole but not the live card");
        check(child("pc-card-init", card) == 0 && staged.size() == 1 && read_file(card) == read_file(staged.front()),
              "PC: relaunch safely seeds after an interrupted first launch");
        const Bytes winning{1, 9, 3};
        write_file(card, winning);
        check(!ps2::os::create_file_once(card, "lost race", 9, why) && read_file(card) == winning &&
              files_starting(dir, "card.ps2.pc-init-") == staged, "PC: publication fails rather than replacing a concurrent winner");
    }
    {
        const fs::path dir = fresh_folder(), card = dir / "card.ps2", other = dir / "other";
        std::error_code ec;
        fs::create_symlink(other, card, ec);
        if (!ec) {
            std::string why;
            check(child("pc-card-none", card) == 0 && !ps2::os::create_file_once(card, "no", 2, why) &&
                  fs::is_symlink(fs::symlink_status(card)) && !fs::exists(other), "PC: dangling symlink is not a missing entry");
            const Bytes linked = valid_card(80);
            write_file(other, linked);
            check(child("pc-card-none", card) == 0 && read_file(other) == linked, "PC: existing card symlink is not used or changed");
            fs::remove(card);
            fs::create_symlink(other, dir / "card.ps2.lock");
            check(child("pc-card-none", card) == 0 && read_file(other) == linked && !fs::exists(card), "PC: lock symlink target is untouched");
        } else std::fprintf(stderr, "SKIP: cannot create card symlink: %s\n", ec.message().c_str());
    }
}

void game_folders() {
    auto &options = ps2::g_options;
    const fs::path base = fs::absolute(g_work).lexically_normal();
    const auto folder = [] { return ps2::os::path(ps2::quick_folder("states")); };
    options.program_path = ps2::os::utf8(base / "disc" / "BOOT.ELF");
    check(folder() == base / "disc" / "states", "without a game folder: states stay beside the program");
    options.game_dir = ps2::os::utf8(base / "game");
    check(folder() == base / "game" / "states", "game folder: states go there instead of beside the program");
    options.memcard_path = ps2::os::utf8(base / "card" / "play.ps2");
    check(folder() == base / "card" / "states", "memory card folder overrides the game folder for user files");
    options.quick_dir = ps2::os::utf8(base / "quick");
    check(folder() == base / "quick" / "states", "quick directory overrides both memory card and game folder");
    options = {};
}

}

int main(int argc, char **argv) {
    if (argc == 3 && std::string(argv[1]).find("card") != std::string::npos) return run_child(argv[1], argv[2]);
    if (argc == 3 && std::string(argv[1]) == "cut-file") return run_child(argv[1], argv[2]);
    g_self = fs::absolute(argv[0]).string();
#ifdef _WIN32
    if (g_self.size() < 4 || g_self.substr(g_self.size() - 4) != ".exe") g_self += ".exe";
#endif
    g_work = argc > 1 ? fs::absolute(argv[1]) : fs::temp_directory_path() / "ps2savetest";
    std::error_code error;
    fs::remove_all(g_work, error);
    fs::create_directories(g_work);
    game_folders();
    card_cases();
    guard_cases();
    pc_card_cases();
    file_cases();
    std::printf("save files: %d of %d checks passed, %d failed\n", checks - failed, checks, failed);
    if (!failed) fs::remove_all(g_work, error);
    return failed ? 1 : 0;
}
