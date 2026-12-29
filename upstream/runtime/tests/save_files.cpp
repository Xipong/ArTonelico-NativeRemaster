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
    if (mode == "pc-card-save" || mode == "pc-card-read")
        return guest_card_child(mode == "pc-card-save");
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
    return run_save_tests(argc, argv, [] {
        pc_card_cases();
        // Interleaved CTRL pairs, two 12-byte pads and DMA lengths in bytes.
        serial_checkpoint({0x100, 0x104, 0x101, 0x105, 0x102, 0x106, 0x103, 0x107},
                          {0x41, 0, 0, 255, 255, 3, 255, 255, 255, 255, 255, 255,
                           0x41, 0, 0, 255, 255, 3, 255, 255, 255, 255, 255, 255}, 48);
    });
}
