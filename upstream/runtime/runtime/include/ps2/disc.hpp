#pragma once

#include "native_file.hpp"

#include <array>
#include <cstddef>
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ps2::disc {

inline constexpr std::uint32_t kSector = 2048;

// Only the emulation thread samples these promise futures. Recording captures
// the decision, replay may defer a warm result or join a cold one at that poll.
inline bool (*observe_read_poll)(bool ready) = nullptr;
inline bool read_ready(bool ready) {
    return observe_read_poll ? observe_read_poll(ready) : ready;
}
template<class T>
bool read_ready(const std::future<T> &result) {
    return read_ready(result.wait_for(std::chrono::seconds::zero()) == std::future_status::ready);
}

using Entry = ::ps2::NativeFileInfo;
using AssetBytes = std::shared_ptr<const std::vector<std::uint8_t>>;

// Mount only an installed .at1layout component roster. ISO/PAK parsing belongs
// to the offline importer, not to the running game or a developer fallback.
bool open(const std::string &path);
bool open_installation(const std::string &directory);
// Preparation owns a private, fully validated installation. It is safe to
// run on a startup worker while the old mount (or no mount) remains visible.
// Only the session owner may publish, exactly once, before game consumers.
class PreparedInstallation {
public:
    PreparedInstallation() = default;
    PreparedInstallation(PreparedInstallation &&) noexcept = default;
    PreparedInstallation &operator=(PreparedInstallation &&) noexcept = default;
    explicit operator bool() const noexcept { return bool(state_); }
    // Read only from this candidate, never the active revision. The boot
    // reader is a private source (mount zero), not a live IOP descriptor.
    NativeFile program() const;
    AssetBytes named_resource(std::string_view name, std::size_t limit) const;
private:
    struct State;
    std::shared_ptr<State> state_;
    static PreparedInstallation prepare_path(const std::string &path);
    bool commit();
    friend bool open(const std::string &path);
    friend PreparedInstallation prepare_installation(const std::string &directory);
    friend bool publish_installation(PreparedInstallation prepared);
};
PreparedInstallation prepare_installation(const std::string &directory);
bool publish_installation(PreparedInstallation prepared);
void close();
bool is_open();
void require_installed_game();
std::uint64_t mount_revision();
void report_archive_stats();
AssetBytes named_resource(std::string_view name, std::size_t limit);
using ::ps2::NativeFile;
NativeFile open_native_file(const std::string &name);
// Return the installed index's declared identity for a current component.
// This does not authenticate the payload; install/import verification owns that.
std::optional<std::array<std::uint8_t,32>> component_declared_sha256(const Entry &file);
// Open an SFD from the authenticated retail movie catalog.
NativeFile open_native_movie(const std::string &name);
// Archive 0 ADX, relative to one bounded member of the mounted source.
NativeFile open_native_stream_member(std::uint32_t member);
// Optional background reads retain the current installation, never a later
// mount. Only the owner calls this factory; the worker uses the returned bank.
using StreamBank = std::function<NativeFile(std::uint32_t)>;
StreamBank prepare_stream_bank();
// Render/IOP owner prepares an exact worker read against the held mounted
// layout. The worker only calls read; the owner checks mount before publishing.
struct NativeRead {
    std::uint64_t mount{};
    std::function<void(void *)> read;
};
// Archive ordinals are stable across raw and split installs of the admitted
// retail layout. Work owns the mount while the caller owns publication.
struct ArchiveMember { std::uint32_t ordinal, bytes; };
struct ArchiveRead {
    std::uint64_t mount{};
    std::function<AssetBytes()> read;
};
std::optional<ArchiveMember> archive_member(std::string_view name);
ArchiveRead prepare_archive_read(ArchiveMember member);
std::function<void()> prepare_archive_warm(ArchiveMember member);
NativeRead prepare_sector_read(std::uint32_t sector, std::uint32_t count);
bool native_read_current(std::uint64_t mount);
using ByteSink = std::function<void(std::size_t offset, const std::uint8_t *data, std::size_t size)>;
// Stage complete sectors of a single installed file. Closed mount, source and allocation
// errors throw before the first callback. The sink
// owns publication policy and may use each pointer only during this call.
void read_sectors(std::uint32_t sector, std::uint32_t count, const ByteSink &sink);
// The CRI device-control ABI may request the original location as metadata.
std::optional<std::uint32_t> native_movie_sector(const std::string &name);
// Publish from the retained file after checking its mount generation. A zero
// generation denotes an unmounted source, such as rom0:ROMVER.
void read_native_file(const NativeFile &file, std::uint64_t offset, void *out, std::size_t size);
void read_native_file(const NativeFile &file, std::uint64_t offset, std::size_t size, const ByteSink &sink);
// Bounded whole-file load for module/LOADFILE consumers. Reads exact installed
// file bytes and publishes out only on success; source errors propagate with
// out empty. Missing/directory/oversized entries return false with out empty.
bool read_file(const std::string &path, std::size_t limit, std::vector<std::uint8_t> &out);
std::optional<Entry> find(const std::string &path);  // Exact installed guest name.

}
