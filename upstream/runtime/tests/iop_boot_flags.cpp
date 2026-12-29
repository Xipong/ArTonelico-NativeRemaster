#include "installed_disc_fixture.hpp"
#include "iop_boot_flags.hpp"

constexpr char kImage[] = "rom0:UDNL cdrom0:\\MODULES\\IOPRP300.IMG;1";

int main() {
    installed_disc_fixture::open();
    check_boot_flags(InvalidLength::reject);
    const auto start = iop::kernel::now();
    for (int pass = 0; pass < 2; ++pass) {
        ee_iop_reset(kImage);
        check((sif::get_reg(4) & kAll) == kAll, "installed services ready on the first poll");
        check(iop::kernel::now() == start, "no virtual drive wait");
    }
    bool rejected = false;
    try {
        ee_iop_reset("rom0:UDNL cdrom0:\\MODULES\\MISSING.IMG;1");
    } catch (const std::runtime_error &) { rejected = true; }
    check(rejected, "missing boot image cannot report a successful reboot");

    return check_restored_flags([] { iop::reset(); }); // Reinstall host endpoints before restoring their state.
}
