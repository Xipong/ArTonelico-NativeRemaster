#include "installed_disc_fixture.hpp"
#include "iop_boot_flags.hpp"

int main() {
    installed_disc_fixture::open();
    return check_boot_flags("rom0:UDNL cdrom0:\\MODULES\\IOPRP300.IMG;1");
}
