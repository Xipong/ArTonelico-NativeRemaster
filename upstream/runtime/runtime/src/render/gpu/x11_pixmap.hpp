#pragma once

#include <cstdint>
#include <memory>
#include <span>

// A private XCB connection owns its own event selection. SDL continues to own
// input and window events on its original display.
namespace ps2::renderer::x11 {

struct Rectangle {
    std::uint32_t x{}, y{}, width{}, height{};
};
enum class WindowStatus { ready, hidden, resized, lost };

class Pixmap {
public:
    static std::unique_ptr<Pixmap> open(void* display, std::uint64_t window,
                                       unsigned width, unsigned height);
    ~Pixmap();
    WindowStatus status();
    // Changed BGRA rows are packed contiguously. An empty span reuses the
    // complete pixmap from the previous accepted presentation.
    bool present(Rectangle changed, std::span<const std::uint8_t> bgra);

private:
    struct Connection;
    explicit Pixmap(std::unique_ptr<Connection> connection);
    std::unique_ptr<Connection> connection_;
};

} // namespace ps2::renderer::x11
