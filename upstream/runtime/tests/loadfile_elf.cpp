#include "installed_disc_fixture.hpp"
#include "loadfile_elf.hpp"

int main() {
    ps2::iop::reset();
    installed_disc_fixture::open(loadfile::make_elf());
    return loadfile::check_program("cdrom0:\\MODULES\\FIXTURE.IRX;1");
}
