#pragma once

#include "card_filesystem.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <future>
#include <string>
#include <vector>

namespace ps2::state {
class Stream;
}

namespace ps2::iop::sio2 {

void state(ps2::state::Stream &s);

void reset();
std::uint32_t read(std::uint32_t a);
void write(std::uint32_t a, std::uint32_t v);
void arm_dma(int channel, std::uint32_t madr, std::uint32_t block_words, std::uint32_t blocks);
void set_buttons(int pad, std::uint16_t pressed_mask);
void set_axis(int pad, int axis, std::uint8_t value);
void set_pressure(int pad, int button, std::uint8_t value);
void set_connected(int pad, bool connected);
struct ControllerSample {
    bool connected{};
    std::uint16_t buttons{};
    std::array<std::uint8_t, 4> axes{};
    std::array<std::uint8_t, 12> pressure{};
};
ControllerSample controller_sample(unsigned port);
bool set_controller_motors(unsigned port, bool small, std::uint8_t large);
std::uint16_t rumble(int pad);
card::Result card_capacity();
card::Result list_card_files(std::string_view pattern, std::size_t skip, std::span<card::Entry> entries);
card::Result count_card_files(std::string_view pattern, std::size_t skip);
card::Status stat_card_file(std::string_view path, card::Entry &entry);
card::Result read_card_data(std::string_view path, std::size_t offset, std::span<std::uint8_t> destination);
card::Result write_card_data(std::string_view path, std::size_t offset, std::span<const std::uint8_t> source);
card::Status create_card_file(std::string_view path);
card::Status create_card_directory(std::string_view path);
card::Status set_card_directory_mode(std::string_view path, std::uint16_t mode);
card::Status delete_card_entry(std::string_view path);
card::Status format_card(bool formatted);
// A receipt is tied to the exact immutable card revision accepted by the
// writer. A native game write may be polled without blocking simulation.
using CardWriteReceipt=std::shared_future<bool>;
enum class CardPersistence { pending, saved, failed };
CardPersistence poll_card_persistence(CardWriteReceipt &,bool wait);
void flush_cards();
bool flush_cards_now(bool hurry);
bool card_write_failed() noexcept;
bool card_image(std::vector<std::uint8_t> &out, bool wait);
// a card image (16384 pages of 528 bytes): what is wrong with it, empty when it is whole; the 16 spare bytes of a page's 512 data bytes
std::string card_problem(const std::uint8_t *data, std::size_t size);
void page_ecc(const std::uint8_t *data, std::uint8_t *spare);

}
