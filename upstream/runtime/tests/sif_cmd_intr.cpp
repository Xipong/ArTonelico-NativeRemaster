#include "sif_cmd_intr.hpp"

int main() {
    return check_sif_commands(iop_fixture::Exports::installed);
}
