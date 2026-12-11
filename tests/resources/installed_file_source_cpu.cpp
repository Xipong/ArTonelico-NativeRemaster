#include "at1_installed_file_source.hpp"
#include "at1_archive_residency.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using ps2::at1::installed_file::Identity;

void check(bool value, const char *why) {
    if (!value) throw std::runtime_error(why);
}
template<class Fn> void refuses(Fn fn) {
    try { fn(); } catch (const std::runtime_error &) { return; }
    throw std::runtime_error("invalid source request succeeded");
}

struct File {
    Identity identity{16, 1, 41, 5, 6};
    std::array<std::uint8_t, 16> data{};
    std::atomic<unsigned> live{}, reads{}, inspections{};
    std::mutex mutex;
};
struct Handle {
    std::shared_ptr<File> file;
    explicit Handle(std::shared_ptr<File> value) : file(std::move(value)) { ++file->live; }
    Handle(Handle &&other) noexcept : file(std::move(other.file)) {}
    Handle &operator=(Handle &&other) noexcept { std::swap(file, other.file); return *this; }
    ~Handle() { if (file) --file->live; }
};
using Source = ps2::at1::installed_file::Source<Handle>;

Identity inspect(const Handle &handle) {
    const std::lock_guard lock(handle.file->mutex);
    ++handle.file->inspections;
    return handle.file->identity;
}
void read(const Handle &handle, std::uint64_t offset, char *out, std::size_t bytes) {
    const std::lock_guard lock(handle.file->mutex);
    ++handle.file->reads;
    check(offset <= handle.file->data.size() && bytes <= handle.file->data.size() - offset,
          "reader received an unchecked extent");
    std::copy_n(handle.file->data.data() + offset, bytes, out);
}

// Models a confined opener, including an independently changing namespace.
// Identity is collected from the actual returned handle. The tests below use
// both staged reads and the real residency owner, not a second cache model.
struct Directory {
    std::shared_ptr<File> current = std::make_shared<File>();
    bool safe = true;
    unsigned opens{}, admission_opens{};
    std::mutex mutex;
    Handle open(Identity &identity, bool admission = false) {
        const std::lock_guard lock(mutex);
        check(safe, "unsafe member ancestor");
        ++opens;
        admission_opens += admission;
        Handle handle(current);
        identity = inspect(handle);
        return handle;
    }
};
Source::Lease admit(const std::shared_ptr<Directory> &directory,
                    const std::shared_ptr<const std::string> &name) {
    return Source::admit(name, *name, 16,
        [directory](Identity &info) { return directory->open(info); }, inspect, read,
        [directory](Identity &info) { return directory->open(info, true); });
}

void source_lifetime() {
    auto directory = std::make_shared<Directory>();
    auto name = std::make_shared<const std::string>("Event/retained.evd");
    const auto file = directory->current;
    file->data.fill(0x3c);
    const std::weak_ptr<Directory> root = directory;
    const std::weak_ptr<const std::string> catalog = name;
    auto source = admit(directory, name);
    check(file->live == 0 && directory->opens == 1 && directory->admission_opens == 1,
          "admission retained a handle or performed two opens");
    auto request = source->request();
    check(file->live == 1, "request did not own exactly one read handle");
    directory.reset(); name.reset(); source.reset();
    check(!root.expired() && !catalog.expired(), "request lost its namespace or catalog owner");
    std::array<std::uint8_t, 16> bytes{};
    request.read(0, bytes);
    request.verify_handle();
    request.verify_path();
    check(file->live == 1 && bytes.front() == 0x3c && bytes.back() == 0x3c,
          "revalidation replaced or leaked the original read handle");
    check(request.source().name() == "Event/retained.evd", "retained name became dangling");
}

void validation_and_bounds() {
    const auto directory = std::make_shared<Directory>();
    const auto name = std::make_shared<const std::string>("fpack/control");
    const auto source = admit(directory, name);
    auto request = source->request();
    std::array<std::uint8_t, 16> output{};
    request.read(16, {});
    refuses([&] { request.read(17, {}); });
    refuses([&] { request.read(16, std::span(output).first(1)); });
    refuses([&] { request.read(UINT64_MAX, std::span(output).first(1)); });
    check(directory->current->reads == 0, "invalid/empty range reached the read backend");
    request.read(4, std::span(output).first(4));
    check(directory->current->reads == 1, "valid range did not use positioned I/O");

    // Same-size in-place edits, even with restored mtime, are rejected by the
    // host change stamp. No content hash replaces the admitted identity.
    ++directory->current->identity.change_time;
    refuses([&] { request.verify_handle(); });
    refuses([&] { request.verify_path(); });
    refuses([&] { source->request(); });
    --directory->current->identity.change_time;
    request.verify_path();

    // Replacing a path with another inode must not authenticate an old held
    // handle. Conversely, a handle inspection alone is not a namespace proof.
    const auto original = directory->current;
    directory->current = std::make_shared<File>();
    ++directory->current->identity.inode;
    request.verify_handle();
    refuses([&] { request.verify_path(); });
    directory->current = original;
    directory->safe = false;
    refuses([&] { request.verify_path(); });
    refuses([&] { source->request(); });
    directory->safe = true;
    request.verify_path();
    check(original->live == 1, "failed validations leaked namespace witnesses");

    refuses([&] { Source::admit(name, *name, 15,
        [directory](Identity &info) { return directory->open(info); }, inspect, read); });
    refuses([&] { Source::admit({}, *name, 16,
        [directory](Identity &info) { return directory->open(info); }, inspect, read); });
}

void residency_publication() {
    using ps2::at1::archive_residency::Cache;
    const auto directory = std::make_shared<Directory>();
    const auto name = std::make_shared<const std::string>("res/texture.tm2");
    const auto original = directory->current;
    original->data.fill(0x17);
    const auto source = admit(directory, name);
    Cache cache(1, 16);
    auto acquire = [&](auto after_read) {
        std::optional<Source::Request> request;
        return cache.acquire(0, 16,
            [&] {
                if (request) request->verify_path();
                else request.emplace(source->request());
            },
            [&](auto *bytes) { request->read(0, {bytes, 16}); after_read(); });
    };
    refuses([&] { acquire([&] { directory->safe = false; }); });
    check(cache.resident_bytes() == 0 && original->live == 0,
          "changed ancestor published resident bytes or retained a handle");
    directory->safe = true;
    refuses([&] { acquire([&] {
        directory->current = std::make_shared<File>();
        ++directory->current->identity.inode;
    }); });
    check(cache.resident_bytes() == 0 && original->live == 0,
          "replaced member passed final publication guard");
    directory->current = original;
    const auto cold = acquire([] {});
    const auto warm = acquire([] { throw std::runtime_error("resident member was read again"); });
    check(cold == warm && cold->front() == 0x17 && original->live == 0,
          "resident bytes unexpectedly retained live file handles");
    ++original->identity.size;
    refuses([&] { acquire([] {}); });
    check(cache.resident_bytes() == 0 && cold->back() == 0x17,
          "revocation corrupted a consumer lease or retained stale residency");
    --original->identity.size;
    const auto fresh = acquire([] {});
    check(fresh != cold && *fresh == *cold, "revoked entry bypassed a fresh request");
}

void independent_requests() {
    const auto directory = std::make_shared<Directory>();
    const auto name = std::make_shared<const std::string>("fpack/parallel.bin");
    const auto source = admit(directory, name);
    for (unsigned i = 0; i != 16; ++i) directory->current->data[i] = i;
    std::array<std::future<std::array<std::uint8_t, 4>>, 8> jobs;
    for (unsigned n = 0; n != jobs.size(); ++n) {
        jobs[n] = std::async(std::launch::async, [source, n] {
            auto request = source->request();
            std::array<std::uint8_t, 4> bytes{};
            request.read(n, bytes);
            request.verify_path();
            return bytes;
        });
    }
    for (unsigned n = 0; n != jobs.size(); ++n) {
        const auto bytes = jobs[n].get();
        check(bytes.front() == n && bytes.back() == n + 3,
              "independent positioned requests shared a mutable cursor");
    }
    check(directory->current->live == 0, "concurrent requests leaked handles");
    const auto second = std::make_shared<Directory>();
    auto first_request = source->request();
    const auto other_source = admit(second, name);
    auto second_request = other_source->request();
    first_request = std::move(second_request);
    check(&first_request.source() == other_source.get() && &second_request.source() == source.get(),
          "request move assignment separated handle and source lifetime");
    first_request.verify_path(); second_request.verify_path();
}
}

int main() try {
    source_lifetime();
    validation_and_bounds();
    residency_publication();
    independent_requests();
    std::cout << "installed sources: retained ownership, exact identity, bounded handles, namespace revocation, publication and positioned I/O PASS\n";
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
