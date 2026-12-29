#include "iop/io.hpp"

namespace ps2::iop::io {
namespace {

constexpr bool dynamic_drivers = false;
constexpr char rom_region() { return 'J'; }

struct DiscFile {
    std::string name;
    disc::NativeFile file;

    bool bind(const std::string &path, std::uint32_t &size) {
        file = disc::open_native_file(path);
        if (!file.read || file.size > UINT32_MAX) return false;
        size = static_cast<std::uint32_t>(file.size);
        name = path;
        return true;
    }

    void read(std::uint64_t offset, void *out, std::size_t n) const {
        disc::read_native_file(file, offset, out, n);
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
        std::string path = f.in_memory ? std::string(romver_name) : f.source.name;
        s.str(path, max_path);
        auto size = f.size;
        s.fields(size, f.position);
        if (s.loading()) {
            f.validate(fd, size);
            if (path != romver_name && device_of(path) != "cdrom")
                throw std::runtime_error("invalid checkpoint file name");
            if (!f.bind(path) || f.size != size)
                throw std::runtime_error("checkpoint file missing or changed");
        }
    }, kFileLimit - kFirstFile);
    if (s.loading()) g_devices.swap(devices);
}

}
