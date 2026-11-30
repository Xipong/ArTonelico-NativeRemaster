#include "at1_native_ui.hpp"
#include <cassert>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>
#include <string_view>
namespace ps2::state {
struct Stream {
    bool reading;
    std::vector<std::uint8_t> &bytes;
    std::size_t cursor = 0;
    void tag(std::string_view) {}
    template<class T> void pod(T &value) {
        if (reading) {
            assert(cursor + sizeof(T) <= bytes.size());
            std::memcpy(&value, bytes.data() + cursor, sizeof(T));
        } else {
            const auto *start = reinterpret_cast<const std::uint8_t*>(&value);
            bytes.insert(bytes.end(), start, start + sizeof(T));
        }
        cursor += sizeof(T);
    }
};
}
namespace at1_scene_capture { void reset_battle_hse() {} }
namespace q38 { void invalidate() {} }
namespace gs::queue {
constexpr int kGifReset = 1;
bool enabled = false;
unsigned reset_messages = 0;
bool active() { return enabled; }
void post(int message, unsigned, unsigned, const void*, unsigned) {
    assert(message == kGifReset);
    ++reset_messages;
}
}
bool hold_here() { return false; }
void drop_held() {}
/* PATH_TYPE */
Path g_paths[4], g_scan[4];
std::uint32_t g_stat = 0;
std::uint64_t g_tags[4][4];
void render_reset();
/* LIFECYCLE */

bool stale_claim = false;
void invalidate_claim() { stale_claim = false; }
int main() {
    at1::native_ui::packet_consumer::invalidate_claims.store(invalidate_claim);
    for (bool queued : {false, true}) {
        gs::queue::enabled = queued;
        stale_claim = true;
        reset();
        assert(!stale_claim);
        // The ordered consumer reset also revokes a claim acquired after the
        // producer reset but before the reset message is delivered.
        stale_claim = true;
        render_reset();
        assert(!stale_claim);
    }
    // Save/load executes the real state boundary. A host claim has no lifetime
    // beyond either operation, while serialized guest state round-trips intact.
    std::vector<std::uint8_t> bytes;
    g_stat = 0x12345678;
    g_tags[1][2] = 0xfedcba9876543210ULL;
    g_paths[2].active = true;
    g_paths[2].loop = 3;
    stale_claim = true;
    ps2::state::Stream save{false, bytes};
    state(save);
    assert(!stale_claim && !bytes.empty());
    reset();
    g_tags[1][2] = 0;
    stale_claim = true;
    ps2::state::Stream load{true, bytes};
    state(load);
    assert(!stale_claim && load.cursor == bytes.size());
    std::vector<std::uint8_t> restored;
    ps2::state::Stream save_again{false, restored};
    state(save_again);
    assert(restored == bytes);
    at1::native_ui::packet_consumer::invalidate_claims.store(nullptr);
}
