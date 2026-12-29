#include "save_files.hpp"
#include "at1_native_resources.hpp"

namespace {
void write_resource_prefix(ps2::state::Writer &writer) {
    ps2::at1_native_resources::session().state(writer, false);
}
} // namespace

int main(int argc, char **argv) {
    return run_save_tests(argc, argv);
}
