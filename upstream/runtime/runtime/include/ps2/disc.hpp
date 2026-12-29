#pragma once

#include "ps2/installed_disc.hpp"
#include <string_view>

namespace ps2::disc {

// Mount only an installed .at1layout component roster. ISO/PAK parsing belongs
// to the offline importer, not to the running game or a developer fallback.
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
void require_installed_game();
void report_archive_stats();
AssetBytes named_resource(std::string_view name, std::size_t limit);
// Open an SFD from the authenticated retail movie catalog.
NativeFile open_native_movie(const std::string &name);
// Archive 0 ADX, relative to one bounded member of the mounted source.
NativeFile open_native_stream_member(std::uint32_t member);
// Optional background reads retain the current installation, never a later
// mount. Only the owner calls this factory; the worker uses the returned bank.
using StreamBank = std::function<NativeFile(std::uint32_t)>;
StreamBank prepare_stream_bank();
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
// The CRI device-control ABI may request the original location as metadata.
std::optional<std::uint32_t> native_movie_sector(const std::string &name);
} // namespace ps2::disc
