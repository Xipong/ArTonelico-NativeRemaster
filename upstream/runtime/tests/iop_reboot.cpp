#include "installed_disc_fixture.hpp"
#include "iop_reboot.hpp"

int main() {
    installed_disc_fixture::open();
    return run_reboot("rom0:UDNL cdrom0:\\MODULES\\IOPRP300.IMG;1");
}
