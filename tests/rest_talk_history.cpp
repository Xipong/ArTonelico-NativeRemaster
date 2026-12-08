unsigned plays;
void unit_007B(Cpu& c, unsigned entry, unsigned depth) {
    switch (entry) {
    case 229: return pending(c, depth);
    case 239: return play(c, depth);
    case 242: // Return from the dialogue player. Its caller commits the actual topic.
        ++plays;
        set32(c.r[2], 1);
        c.pc = c.r[31].w[0];
        return;
    default: throw std::runtime_error("unexpected rest menu entry");
    }
}
void unit_0022(Cpu& c, unsigned entry, unsigned depth) {
    if (entry == 363) return commit_topic(c, depth);
    if (entry == 369) return update_talk_total(c, depth);
    throw std::runtime_error("unexpected Talk Matter service");
}

constexpr unsigned owner = 0x1800000, caller = 0x123450;
using Handler = void (*)(Cpu&, unsigned);
void run(Handler fn) {
    Cpu c{};
    c.r[29].w[0] = owner;
    c.r[31].w[0] = caller;
    c.r[4].w[0] = owner;
    c.budget = 100000;
    fn(c, 0);
    check(c.pc == caller && c.r[29].w[0] == owner, "retail rest menu return");
}

void session(bool candidate, unsigned heroine, unsigned count, bool reverse) {
    std::memset(g_ram + owner, 0, 8336);
    std::memset(g_ram + owner + 8336, 0xa5, 512);
    constexpr unsigned topics = 0xd054c0, descriptors = 0x7361b0;
    std::memset(g_ram + topics, 0, 8 * 254);
    const unsigned heard_total = 0xd05fb0 + (heroine == 2 ? 8 : 16) + 4;
    st32(heard_total, 0);
    st16(owner + 2288, heroine);
    std::vector<unsigned> selected;
    for (unsigned i = 0; i < 254 && selected.size() < count; ++i) {
        if (ld16(descriptors + 28*i) == heroine) {
            st8(topics + 8*i, 2);
            selected.push_back(i);
        }
    }
    check(selected.size() == count, "enough authored topics for this heroine");
    plays = 0;
    run(pending);
    st16(owner + 2292, 0xffff);
    run(candidate ? fixed : stock);
    run(close_rest);
    check(!plays && ld16(owner) == 17, "no selected topic / cancel");
    for (unsigned i = 0; i < count; ++i) {
        check(ld16(owner + 2802) == count - i, "each pending row is retained until heard");
        const unsigned visible = std::min(5u, count - i);
        unsigned row = ld16(owner + 2294 + 2*(reverse ? visible - 1 : 0));
        st16(owner + 2292, row);
        run(candidate ? fixed : stock);
        check(ld8(topics + 8*row) == 3 && plays == i + 1, "heard once via the retail completion path");
        check(ld32(heard_total) == i + 1, "retail heroine talk total advanced once");
        if (!candidate && i == 10)
            check(row != 11 && ld16(owner + 8308) == row, "eleventh topic ID overwrites the stock counter");
        run(next_page);
        check(ld16(owner) == (i + 1 == count ? 12 : 9), "next topic page or normal rest exit");
    }
    run(close_rest);
    check(ld16(owner) == (count ? 14 : 17), "ordinary end-of-rest branch");
    for (auto row : selected) check(ld8(topics + 8*row) == 3, "all topics committed");
    const bool intact = std::all_of(g_ram + owner + 8336, g_ram + owner + 8848,
                                    [](std::uint8_t b) { return b == 0xa5; });
    check(intact == (candidate || count <= 11), "caller frame integrity after the twelfth selection");
}

int main(int argc, char** argv) {
    check(argc == 2, "ELF path");
    std::ifstream file(argv[1], std::ios::binary);
    std::vector<char> elf((std::istreambuf_iterator<char>(file)), {});
    check(elf.size() == 9974324, "retail ELF size");
    std::memcpy(g_ram + 0x100000, elf.data() + 0x1000, 9938616);
    for (unsigned heroine : {2u, 7u}) {
        for (unsigned count : {0u, 1u, 10u, 11u, 12u, 20u}) {
            for (bool candidate : {false, true})
                for (bool reverse : {false, true})
                    session(candidate, heroine, count, reverse);
        }
    }
}
