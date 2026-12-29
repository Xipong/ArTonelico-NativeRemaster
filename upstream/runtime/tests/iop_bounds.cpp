#include "installed_disc_fixture.hpp"
#include "iop_bounds.hpp"

int main() {
    return run_bounds(iop_fixture::Exports::installed, [] {
        std::vector<std::uint8_t> tail(sector + 3, 0x5E);
        std::memcpy(tail.data() + sector - 1, "abcd", 4);
        installed_disc_fixture::open(tail);
        check_file_mirrors("cdrom0:\\MODULES\\FIXTURE.IRX;1");

        // The large CDVD transfer needs a resource spanning IOP RAM.
        std::vector<std::uint8_t> disc_image(iop::kRamSize, 0x5E);
        installed_disc_fixture::open(disc_image);
        const auto source = ps2::disc::find("MODULES/FIXTURE.IRX").value();
        ee_put32(kArgs, kRecv + 0x1000);
        ee_call(0x80000001u, 255, kArgs, 4, kRecv, 4);
        ee_put32(kArgs + 12, 999); ee_put32(kArgs + 16, 0x1000000); ee_put32(kArgs + 20, 0xFFFFFFFFu);
        const auto t0 = std::chrono::steady_clock::now();
        ee_call(0x80000001u, 2, kArgs, 24, kRecv, 4);
        check(seconds_since(t0) < 1.0 && padding_intact() && ee_get32(kRecv + 0x1010) == static_cast<std::uint32_t>(-9),
              "a fileio read of 4 GiB is cut to EE memory and answers its invalid descriptor");
        return source.sector;
    });
}
