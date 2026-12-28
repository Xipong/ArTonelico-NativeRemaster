#include "iop/io.hpp"
#include "iop/file_cursor.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <memory>

namespace ps2::iop::io {
namespace {

constexpr bool dynamic_drivers = false;

constexpr auto romver = rom_version('J');

disc::NativeFile resolve(const std::string &path) {
    if (path == romver_name)
        return {0, romver.size(), [](std::uint64_t offset, void *out, std::size_t bytes) {
            if (offset > romver.size() || bytes > romver.size() - offset || (bytes && !out))
                throw std::runtime_error("read outside ROMVER");
            if (bytes) std::memcpy(out, romver.data() + offset, bytes);
        }};
    return disc::open_native_file(path);
}

struct File : FileCursor {
    disc::NativeFile source;
    std::string name;

    bool bind(const std::string &path) {
        source = resolve(path);
        if (!source.read || source.size > UINT32_MAX) return false;
        name = path;
        return true;
    }

    std::uint32_t length() const { return static_cast<std::uint32_t>(source.size); }

    void read(std::uint8_t *out, std::uint32_t n) const {
        disc::read_native_file(source, position, out, n);
    }

    void read_to(const disc::ByteSink &sink, std::uint32_t n) const {
        disc::read_native_file(source, position, n, sink);
    }
};

}
}

#include "iop/io_services.inl"

namespace ps2::iop::io {

void state(ps2::state::Stream &s) {
    s.tag("files");
    const auto count = s.count(g_devices.size(), kMaxDevices);
    std::vector<Device> devices;
    if (s.loading()) devices.resize(count);
    for (auto &device : s.loading() ? devices : g_devices) {
        s.str(device.name, 256);
        s.pod(device.address);
    }
    s.keyed_map(g_files, [&s](int fd, File &f) {
        s.str(f.name, max_path);
        auto size = f.length();
        s.fields(size, f.position);
        if (s.loading()) {
            f.validate(fd, size);
            if (f.name != romver_name && device_of(f.name) != "cdrom")
                throw std::runtime_error("invalid checkpoint file name");
            auto source = resolve(f.name);
            if (!source.read || source.size != size)
                throw std::runtime_error("checkpoint file missing or changed");
            f.source = std::move(source);
        }
    }, kFileLimit - kFirstFile);
    if (s.loading()) g_devices.swap(devices);
}

}
