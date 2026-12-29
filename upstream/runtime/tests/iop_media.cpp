#include "installed_disc_fixture.hpp"
#include "iop_media.hpp"

int main() {
    if (!iop_media::modules()) return 1;
    const auto bytes = iop_media::payload();
    installed_disc_fixture::open(bytes);
    const auto entry = ps2::disc::find("cdrom0:\\MODULES\\FIXTURE.IRX;1");
    if (!entry || entry->size != bytes.size()) return 1;
    iop_media::read_pair(entry->sector, bytes, 0);
    return iop_media::result();
}
