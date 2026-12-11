#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace ps2::at1::installed_file {

// Metadata belongs to the actual no-follow handle, never to an unchecked
// path stat. Host timestamps are opaque and only compared within this mount.
struct Identity {
    std::uint64_t size, device, inode, write_time, change_time;
    bool operator==(const Identity &) const = default;
};

// A compiled opening capability and the identity admitted through it. The
// owner of name keeps the authenticated catalog alive after the bank goes
// away. No open handle is kept merely because a member exists in the catalog.
template<class Handle>
class Source : public std::enable_shared_from_this<Source<Handle>> {
public:
    using Open = std::function<Handle(Identity &)>;
    using Inspect = Identity (*)(const Handle &);
    using Read = void (*)(const Handle &, std::uint64_t, char *, std::size_t);
    using Lease = std::shared_ptr<const Source>;

    // One request owns its source and positioned-I/O handle. It can outlive
    // a bank/remount, but publication into a game still requires its mount
    // generation to be current. Destruction closes the handle before the
    // opening capability and its directory pins can disappear.
    class Request {
        friend class Source;
    public:
        Request(Request &&) noexcept = default;
        Request &operator=(Request &&other) noexcept {
            // Exchange the complete ownership pair. Releasing the old source
            // first could drop its directory pins before its file is closed.
            std::swap(source_, other.source_);
            std::swap(file_, other.file_);
            return *this;
        }
        Request(const Request &) = delete;
        Request &operator=(const Request &) = delete;

        void read(std::uint64_t offset, std::span<std::uint8_t> output) const {
            if (offset > source_->size() || output.size() > source_->size() - offset ||
                (!output.empty() && !output.data()))
                source_->fail("read outside admitted member");
            if (!output.empty()) source_->read_(file_, offset,
                reinterpret_cast<char *>(output.data()), output.size());
        }

        // Range callers consume the same open file. Whole-member residency
        // additionally checks the current namespace before publishing, so a
        // replaced leaf/parent cannot make old resident bytes look current.
        void verify_handle() const {
            if (source_->inspect_(file_) != source_->identity_)
                source_->fail("member changed while reading");
        }

        void verify_path() const {
            // Keep the handle that supplied the data alive during this check.
            // Do not exchange it for the freshly opened namespace witness.
            const auto witness = source_->open_verified();
            (void)witness;
        }

        const Source &source() const { return *source_; }

    private:
        Request(Lease source, Handle file)
            : source_(std::move(source)), file_(std::move(file)) {}
        Lease source_;
        Handle file_;
    };

    static Lease admit(std::shared_ptr<const void> name_owner, std::string_view name,
                       std::uint64_t bytes, Open open, Inspect inspect, Read read,
                       Open admission = {}) {
        if (!name_owner || name.empty() || !open || !inspect || !read)
            throw std::runtime_error("installed file: missing source capability");
        Identity identity{};
        // Admission can build/pin the parent capabilities through its full
        // traversal; live requests use the compiled equivalent afterwards.
        const auto file = admission ? admission(identity) : open(identity);
        if (identity.size != bytes)
            throw std::runtime_error("installed file: member size mismatch: " + std::string(name));
        return Lease(new Source(std::move(name_owner), name, identity,
                                std::move(open), inspect, read));
    }

    Request request() const {
        return Request(this->shared_from_this(), open_verified());
    }

    std::string_view name() const { return name_; }
    std::uint64_t size() const { return identity_.size; }
    const Identity &identity() const { return identity_; }

private:
    Source(std::shared_ptr<const void> name_owner, std::string_view name, Identity identity,
           Open open, Inspect inspect, Read read)
        : name_owner_(std::move(name_owner)), name_(name), identity_(identity),
          open_(std::move(open)), inspect_(inspect), read_(read) {}

    [[noreturn]] void fail(const char *why) const {
        throw std::runtime_error("installed file: " + std::string(why) + ": " + std::string(name_));
    }

    Handle open_verified() const {
        Identity current{};
        auto file = open_(current);
        if (current != identity_) fail("member changed since admission");
        return file;
    }

    const std::shared_ptr<const void> name_owner_;
    const std::string_view name_;
    const Identity identity_;
    const Open open_;
    const Inspect inspect_;
    const Read read_;
};

} // namespace ps2::at1::installed_file
