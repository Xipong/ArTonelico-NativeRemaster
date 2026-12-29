#include "installed_disc_fixture.hpp"
#include "iop_media.hpp"

int main() {
    if (!iop_media::modules()) return 1;
    const auto bytes = iop_media::payload();
    installed_disc_fixture::open(bytes);
    const auto entry = ps2::disc::find("cdrom0:\\MODULES\\FIXTURE.IRX;1");
    if (!entry || entry->size != bytes.size()) return 1;
    iop_media::installed_read(entry->sector, bytes);
    return iop_media::result();
}
