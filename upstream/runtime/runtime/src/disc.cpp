#include "ps2/disc.hpp"
#include "ps2/os.hpp"
#include "at1_io_tail.hpp"
#include "at1_game_data_layout.hpp"
#include "at1_encounter_hud.hpp"

#include <cstdio>
#include <stdexcept>
#include <utility>

namespace ps2::disc {
using InstalledLayout = at1::data::Layout;
using ReadScope = at1_io_tail::ReadScope;
}

#include "disc/installed.inl"

namespace ps2::disc {

void close() {
    ++g_mount;
    g_native_layout.reset();
    at1_encounter_hud::bind_installed();
}

struct PreparedInstallation::State {
    std::shared_ptr<at1::data::Layout> layout;
    at1_encounter_hud::Atlas atlas;
    std::string path;
};

PreparedInstallation PreparedInstallation::prepare_path(const std::string &path) {
    try {
        const auto host_path = os::path(path);
        if (detail::upper(os::utf8(host_path.extension())) != ".AT1LAYOUT") {
            std::fprintf(stderr, "[disc] unsupported input %s: expected a .at1layout component index\n", path.c_str());
            return {};
        }
        auto source = std::make_shared<at1::data::Layout>();
        std::string why;
        if (!source->open(host_path, why)) {
            std::fprintf(stderr, "[disc] %s: %s\n", path.c_str(), why.c_str());
            return {};
        }
        if (!source->find("SYSTEM.CNF") || !source->find("SLPS_256.04"))
            throw std::runtime_error("missing installed SYSTEM.CNF or SLPS_256.04");
        auto atlas = at1_encounter_hud::Atlas::load(*source);
        PreparedInstallation result;
        result.state_ = std::make_shared<State>(State{std::move(source), std::move(atlas), path});
        return result;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[disc] native mount failed: %s\n", error.what());
        return {};
    }
}

bool PreparedInstallation::commit() {
    if (!state_) return false;
    auto accepted = std::exchange(state_, {});
    g_native_layout = std::move(accepted->layout);
    at1_encounter_hud::bind_installed(std::move(accepted->atlas));
    std::fprintf(stderr, "[disc] %s: %zu installed files\n", accepted->path.c_str(), g_native_layout->component_count());
    return true;
}

bool open(const std::string &path) {
    close();
    return PreparedInstallation::prepare_path(path).commit();
}

PreparedInstallation prepare_installation(const std::string &directory) {
    try {
        return PreparedInstallation::prepare_path(os::utf8(os::path(directory) / "disc.at1layout"));
    } catch (const std::exception &error) {
        std::fprintf(stderr, "[game-data] %s\n", error.what());
        return {};
    }
}

bool publish_installation(PreparedInstallation prepared) {
    close();
    return prepared.commit();
}

bool open_installation(const std::string &path) {
    close();
    return prepare_installation(path).commit();
}

void require_installed_game() {
    if (!g_native_layout || !g_native_layout->matches_retail_index())
        throw std::runtime_error("[disc] the installed game data is unavailable");
}

AssetBytes program_image() {
    return g_native_layout ? g_native_layout->program_image() : AssetBytes{};
}

AssetBytes PreparedInstallation::program() const {
    return state_ ? state_->layout->program_image() : AssetBytes{};
}

AssetBytes PreparedInstallation::named_resource(std::string_view name, std::size_t limit) const {
    return state_ ? read_named(*state_->layout, name, limit) : AssetBytes{};
}

} // namespace ps2::disc
