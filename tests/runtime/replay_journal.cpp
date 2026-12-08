#include "replay_journal.hpp"

#include <cassert>
#include <fstream>
#include <iterator>

int main(int argc, char **argv) {
    assert(argc == 2);
    auto *file = std::fopen(argv[1], "wb");
    assert(file);
    ps2::quick::ReplayJournal journal;
    const auto contents = [&] {
        std::ifstream in(argv[1], std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    journal.buffer = "p1 1 FFFF 128 128 128 128 0 0 1\n";
    journal.checkpoint(15);
    assert(journal.complete(file, 15, 0x10203040));
    journal.checkpoint(30);
    journal.buffer += "p2 31 FFFE 128 128 128 128 0 0 1\n";
    journal.checkpoint(45);
    journal.checkpoint(60);
    assert(journal.flush(file));
    const std::string head = "p1 1 FFFF 128 128 128 128 0 0 1\nh 15 10203040\n";
    const std::string pad = "p2 31 FFFE 128 128 128 128 0 0 1\n";
    assert(contents() == head + "e 30 --------\n" + pad + "e 45 --------\ne 60 --------\n");
    // A second periodic flush only appends, even if the oldest hash is still waiting.
    journal.checkpoint(75);
    assert(journal.flush(file));
    journal.checkpoint(90);
    assert(journal.complete(file, 30, 0xabcdef01));
    assert(journal.complete(file, 45, 0x98765432));
    assert(journal.complete(file, 60, 0x000abcde));
    assert(journal.complete(file, 75, 0x07070707));
    assert(journal.complete(file, 90, 0x12345678));
    journal.buffer += "e 91\n";
    assert(journal.flush(file));
    assert(std::fclose(file) == 0);
    assert(contents() == head + "h 30 abcdef01\n" + pad +
           "h 45 98765432\nh 60 000abcde\nh 75 07070707\nh 90 12345678\ne 91\n");
}
