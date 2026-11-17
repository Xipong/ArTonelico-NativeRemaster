#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace ps2::at1_native_resources {
struct Asset {
    std::string source_name, logical_name, asset_id, source_container;
    std::uint32_t ordinal{}, sector{}, compressed_size{}, decoded_size{}, offset{};
};

// Read-only decoded-resource boundary. It does not authorize a source identity,
// decode arbitrary formats, own guest allocations or associate a GPU texture.
//
// A provider is configured only while EE is stopped and there are no pending
// prepare/finish allocations. Metadata and payload views must remain unchanged
// until that configuration ends; finish must see the bytes selected by prepare.
// An unknown name returns nullptr; an unknown ordinal returns an empty span.
// A successful lookup's ordinal refers to exactly decoded_size payload bytes.
//
// The caller remains responsible for reviewed ELF/format admission. After a
// successful prepare, failure is fatal rather than falling back to a second
// allocation. The existing Package is the sole gameplay implementation.
class ResourceProviderView {
public:
    template<class Owner>
    static ResourceProviderView bind(const Owner &owner) {
        return {&owner,
            [](const void *p, std::string_view name) -> const Asset * {
                return static_cast<const Owner *>(p)->find(name);
            },
            [](const void *p, std::size_t ordinal) -> std::span<const std::uint8_t> {
                return static_cast<const Owner *>(p)->payload(ordinal);
            }};
    }
    // A view cannot extend an owner's lifetime. Reject temporary owners rather
    // than borrowing storage that disappears at the end of the expression.
    template<class Owner> static ResourceProviderView bind(const Owner &&) = delete;
    const Asset *find(std::string_view name) const { return find_(owner_, name); }
    std::span<const std::uint8_t> payload(std::size_t ordinal) const {
        return payload_(owner_, ordinal);
    }
private:
    ResourceProviderView(const void *owner,
                         const Asset *(*find)(const void *, std::string_view),
                         std::span<const std::uint8_t> (*payload)(const void *, std::size_t))
        : owner_(owner), find_(find), payload_(payload) {}
    const void *owner_;
    const Asset *(*find_)(const void *, std::string_view);
    std::span<const std::uint8_t> (*payload_)(const void *, std::size_t);
};
}
