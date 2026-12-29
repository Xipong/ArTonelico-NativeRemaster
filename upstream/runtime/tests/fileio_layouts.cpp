#include "fileio_layouts.hpp"
#include "installed_disc_fixture.hpp"

int main() {
    ps2::iop::reset();
    const auto mount = [] { installed_disc_fixture::open({}, "BOOT2 = cdrom0:\\SLPS_256.04;1\r\nVER = 1.00\r\n"); };
    mount();
    fileio::reboot_with_image("rom0:UDNL cdrom0:\\MODULES\\IOPRP300.IMG;1");
    const fileio::Client client;
    fileio::check(client.register_buffer() == 0x30303033u, "LOADFILE version from installed module");
    client.async_rom("0220JC20");
    client.direct_rom("0220JC20");
    mount();
    client.direct_disc("0220JC20");
    client.async_disc();
    return fileio::result("FILEIO RPC");
}
