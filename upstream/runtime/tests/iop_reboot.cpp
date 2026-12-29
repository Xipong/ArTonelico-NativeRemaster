#include "installed_disc_fixture.hpp"
#include "iop_reboot.hpp"

int main() {
    installed_disc_fixture::open();
    return run_reboot({12}, [](int) {
        ee_iop_reset("rom0:UDNL cdrom0:\\MODULES\\IOPRP300.IMG;1", 0);
    });
}
