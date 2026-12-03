#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace ps2::iop::at1_ezmidi {

struct AssetSpan {
    std::uint32_t offset{}, bytes{};
};

struct BankAsset {
    std::string_view archive;
    AssetSpan sequence, header, body;
};

// The first row is the only installed sequenced BGM. The remaining rows
// follow the retail field/battle/environment bank descriptor order.
// The pinned ELF puts these nested pack extents at 0x3FE058 and 0x408D48.
inline constexpr std::array<BankAsset, 39> bank_assets{{
    {"fpack/bgm_qv_chikaku.fp", {0, 10282}, {12288, 1839}, {14336, 670592}},
    {"fpack/se_ANM_BASIC.fp", {0, 809}, {2048, 1547}, {4096, 239872}},
    {"fpack/se_ANM_MONSTER.fp", {0, 708}, {2048, 1014}, {4096, 151040}},
    {"fpack/se_BEF_BASIC.fp", {0, 1677}, {2048, 3408}, {6144, 889696}},
    {"fpack/se_QV_BASIC.fp", {0, 420}, {2048, 618}, {4096, 124192}},
    {"fpack/se_SYSTEM.fp", {0, 245}, {2048, 453}, {4096, 98752}},
    {"fpack/seenv_ENV_CAVE01.fp", {0, 137}, {2048, 240}, {4096, 274336}},
    {"fpack/seenv_ENV_CRAFT01.fp", {0, 137}, {2048, 239}, {4096, 99488}},
    {"fpack/seenv_ENV_CRAFT02.fp", {0, 137}, {2048, 238}, {4096, 100736}},
    {"fpack/seenv_ENV_CRAFT03.fp", {0, 137}, {2048, 239}, {4096, 100832}},
    {"fpack/seenv_ENV_ENGINE01.fp", {0, 137}, {2048, 239}, {4096, 100832}},
    {"fpack/seenv_ENV_ENGINE02.fp", {0, 137}, {2048, 332}, {4096, 155744}},
    {"fpack/seenv_ENV_ENGINE03.fp", {0, 137}, {2048, 239}, {4096, 100832}},
    {"fpack/seenv_ENV_ENGINE04.fp", {0, 137}, {2048, 239}, {4096, 100832}},
    {"fpack/seenv_ENV_EVIL01.fp", {0, 137}, {2048, 240}, {4096, 225952}},
    {"fpack/seenv_ENV_EVIL02.fp", {0, 137}, {2048, 242}, {4096, 449760}},
    {"fpack/seenv_ENV_EVIL03.fp", {0, 137}, {2048, 240}, {4096, 137184}},
    {"fpack/seenv_ENV_FOREST01.fp", {0, 137}, {2048, 241}, {4096, 358176}},
    {"fpack/seenv_ENV_FOREST02.fp", {0, 137}, {2048, 416}, {4096, 496704}},
    {"fpack/seenv_ENV_FOREST03.fp", {0, 137}, {2048, 240}, {4096, 384064}},
    {"fpack/seenv_ENV_HALL01.fp", {0, 137}, {2048, 237}, {4096, 100640}},
    {"fpack/seenv_ENV_HALL02.fp", {0, 137}, {2048, 237}, {4096, 100736}},
    {"fpack/seenv_ENV_HALL03.fp", {0, 137}, {2048, 239}, {4096, 100800}},
    {"fpack/seenv_ENV_HORN01.fp", {0, 137}, {2048, 240}, {4096, 178720}},
    {"fpack/seenv_ENV_HORN02.fp", {0, 301}, {2048, 449}, {4096, 657264}},
    {"fpack/seenv_ENV_NIGHT01.fp", {0, 137}, {2048, 240}, {4096, 542208}},
    {"fpack/seenv_ENV_NIGHT02.fp", {0, 137}, {2048, 238}, {4096, 542208}},
    {"fpack/seenv_ENV_NIGHT03.fp", {0, 137}, {2048, 238}, {4096, 542208}},
    {"fpack/seenv_ENV_QUAKE01.fp", {0, 137}, {2048, 240}, {4096, 133216}},
    {"fpack/seenv_ENV_QUAKE02.fp", {0, 137}, {2048, 240}, {4096, 133216}},
    {"fpack/seenv_ENV_ROOM01.fp", {0, 137}, {2048, 242}, {4096, 274880}},
    {"fpack/seenv_ENV_ROOM02.fp", {0, 137}, {2048, 554}, {4096, 461024}},
    {"fpack/seenv_ENV_TOWN01.fp", {0, 137}, {2048, 240}, {4096, 351168}},
    {"fpack/seenv_ENV_TOWN02.fp", {0, 137}, {2048, 240}, {4096, 345664}},
    {"fpack/seenv_ENV_TOWN03.fp", {0, 137}, {2048, 240}, {4096, 345664}},
    {"fpack/seenv_ENV_WIND01.fp", {0, 137}, {2048, 239}, {4096, 285568}},
    {"fpack/seenv_ENV_WIND02.fp", {0, 137}, {2048, 239}, {4096, 515968}},
    {"fpack/seenv_ENV_WIND03.fp", {0, 137}, {2048, 334}, {4096, 447776}},
    {"fpack/seenv_ENV_WIND04.fp", {0, 247}, {2048, 379}, {4096, 594336}},
}};

}
