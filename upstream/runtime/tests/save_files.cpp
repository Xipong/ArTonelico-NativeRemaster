#include "save_files.hpp"

namespace {
void check_unusable(const fs::path &card, const std::string &what, const Bytes &earlier) {
    check(child("no-card", card) == 0, what + ": no card is mounted");
    const auto fresh = card.parent_path() / "card.fresh.ps2";
    if (earlier.empty()) check(!fs::exists(fresh), what + ": no substitute file");
    else check(read_file(fresh) == earlier, what + ": the alternate file stays untouched");
}

void check_damaged(const fs::path &card, const Bytes &damage) {
    check(child("no-card", card) == 0, "damaged, no backup: no card is mounted");
    check(read_file(card) == damage && !fs::exists(card.parent_path() / "card.fresh.ps2"),
          "damaged, no backup: original unchanged and no substitute file");
}

// Guest-side filesystem observer using the actual SIO2 card packets, not card_image() or a raw image patch. It walks the
// superblock, indirect FAT, FAT and directory, appends a file to the initially empty root, and follows the links on readback.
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

int run_pc_child(const std::string &mode, const std::string &card) {
    ps2::g_options.memcard_path = card;
    ps2::os::cut_before_publish = mode == "pc-card-cut";
    ps2::g_options.user_data_dir = ps2::os::utf8(ps2::os::path(card).parent_path());
    ps2::iop::sio2::reset();
    Bytes image;
    const bool present = ps2::iop::sio2::card_image(image, true);
    if (mode == "pc-card-none") return present ? 1 : 0;
    if (!present) return 1;
    if (mode == "pc-card-blank") return image == Bytes(kCardBytes, 0xFF) ? 0 : 1;
    if (mode == "pc-card-save" || mode == "pc-card-read") {
        try { return card_fs(mode == "pc-card-save") ? 0 : 1; }
        catch (const std::exception &e) { std::fprintf(stderr, "%s\n", e.what()); return 1; }
    }
    return whole(image) && image[0] == 'S' ? 0 : 1;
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
        check(child("pc-card-blank", custom) == 0 && !fs::exists(custom), "PC: a custom card is not seeded at a non-default path");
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
    options.game_data_dir = ps2::os::utf8(base / "game-data");
    options.user_data_dir = ps2::os::utf8(base / "user");
    options.memcard_path = ps2::os::utf8(base / "external" / "play.ps2");
    check(folder() == base / "user" / "states", "states use the selected user directory");
    options = {};
}

} // namespace

int main(int argc, char **argv) {
    if (argc == 3 && std::string(argv[1]).starts_with("pc-card-")) return run_pc_child(argv[1], argv[2]);
    return run_save_tests(argc, argv, pc_card_cases);
}
