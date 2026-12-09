#include "at1_source_witness.hpp"
#include "../../fixtures/ee_ram_only.hpp"
#include "../../fixtures/retail_ee_image.hpp"
#include <cassert>
#include <iostream>

using namespace ps2;
namespace proofs = source_memory_revision;
namespace witnesses = source_witness;

// The depth effect reads live face indices beyond the immutable admission
// witnesses. Its independent data subscription must survive catalogue edits.
constexpr unsigned effect_faces = 0x88e1c0, effect_face_bytes = 156 * 6;
static_assert(proofs::covers_data(proofs::Proof::effect_mesh, effect_faces, effect_face_bytes));

template<unsigned index = 0>
unsigned verify() {
    if constexpr (index == unsigned(proofs::Proof::count)) return 0;
    else {
        constexpr auto proof = proofs::Proof(index);
        unsigned checked = 0;
        if constexpr (!witnesses::witnesses<proof>.empty()) {
            const auto matches = witnesses::matches<proof>;
            assert(matches());
            for (const auto &witness : witnesses::witnesses<proof>) {
                // Every byte goes through the production store notification,
                // including page boundaries and the last byte of each span.
                for (unsigned offset = 0; offset < witness.bytes; ++offset) {
                    const auto address = witness.address + offset;
                    const auto original = g_ram[address];
                    store_ram(address, std::uint8_t(original ^ 1));
                    assert(!matches());
                    store_ram(address, original);
                    assert(matches());
                    ++checked;
                }
            }
            const auto first = witnesses::witnesses<proof>.front().address;
            const auto original = g_ram[first];
            // A whole-image replacement invalidates warm checks even at the
            // same host address. Foreign images never reuse the tracked cache.
            g_ram[first] ^= 1;
            proofs::replace_ram(g_ram);
            assert(!matches());
            store_ram(first, original);
            assert(matches());
            proofs::replace_ram(nullptr);
            assert(matches());
            g_ram[first] ^= 1;
            assert(!matches());
            g_ram[first] = original;
            assert(matches());
            proofs::replace_ram(g_ram);
        }
        return checked + verify<index + 1>();
    }
}

int main(int argc, char **argv) {
    assert(argc == 2);
    ee_fixture::load_retail_payload(argv[1], g_ram);
    proofs::replace_ram(g_ram);
    for (unsigned page = 0; page < ram_write_pages::count; ++page)
        assert(bool(ram_write_pages::load(page) & ram_write_pages::source) == proofs::watches_page(page));
    auto face_revision = proofs::revision(g_ram, proofs::Proof::effect_mesh);
    for (unsigned offset = 0; offset < effect_face_bytes; ++offset) {
        const auto address = effect_faces + offset;
        store_ram(address, g_ram[address]);
        assert(proofs::revision(g_ram, proofs::Proof::effect_mesh) == ++face_revision);
    }
    std::cout << "source witnesses: " << verify() << " independently mutated bytes\n";
}
