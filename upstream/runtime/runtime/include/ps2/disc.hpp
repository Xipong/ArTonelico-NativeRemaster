#pragma once

#include "ps2/installed_disc.hpp"
#include <string_view>

namespace ps2::disc {

// Mount only an installed .at1layout component roster. ISO/PAK parsing belongs
// to the offline importer, not to the running game or a developer fallback.
bool open_installation(const std::string &directory);
// Pin the immutable program already admitted by this mount.
AssetBytes program_image();
// Preparation owns a private, fully validated installation. It is safe to
// run on a startup worker while the old mount (or no mount) remains visible.
// Only the session owner may publish, exactly once, before game consumers.
class PreparedInstallation {
public:
    PreparedInstallation() = default;
    PreparedInstallation(PreparedInstallation &&) noexcept = default;
    PreparedInstallation &operator=(PreparedInstallation &&) noexcept = default;
    explicit operator bool() const noexcept { return bool(state_); }
    // Read only from this candidate, never the active revision.
    AssetBytes program() const;
    AssetBytes named_resource(std::string_view name, std::size_t limit) const;
private:
    struct State;
    std::shared_ptr<State> state_;
    static PreparedInstallation prepare_path(const std::string &path);
    bool commit();
    friend bool open(const std::string &path);
    friend bool open_installation(const std::string &directory);
    friend PreparedInstallation prepare_installation(const std::string &directory);
    friend bool publish_installation(PreparedInstallation prepared);
};
PreparedInstallation prepare_installation(const std::string &directory);
bool publish_installation(PreparedInstallation prepared);
void close();
void require_installed_game();
} // namespace ps2::disc
