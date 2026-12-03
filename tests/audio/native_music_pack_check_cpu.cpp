#include "ps2/native_lossless_game.hpp"
#include "at1_audio_contract.hpp"
#include <cassert>
#include <iostream>

int main(int argc, char **argv) {
    assert(argc == 2 || argc == 3);
    using namespace ps2::iop::native_music;
    const std::filesystem::path manifest(argv[1]);
    const auto configured = configure_game_lossless(ps2::at1_native_music::retail_sha256, manifest);
    const auto selected = game_lossless_source();
    assert(bool(selected) == configured);
    const auto result = inspect_game_lossless_pack(manifest, std::cout, argc == 3);
    assert(game_lossless_source() == selected);
    return result;
}
