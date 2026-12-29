#include "vu_micro.hpp"
#include "vu_regression.hpp"

int main() {
    using namespace ps2;
    return test::vu_regression(g_vu0_code, g_vu0_mem, vu::regs(),
                               [] { vu::code_changed(); }, [] { vu::run(0); });
}
