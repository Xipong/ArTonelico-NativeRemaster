#include "at1_texture_label_bindings.hpp"
#include <cassert>

const ps2::at1_texture_labels::Binding *startup_consumer();

int main() {
    const auto *binding = &at1_texture_label_binding;
    assert(startup_consumer() == binding);
    assert(ps2::at1_texture_labels::startup_binding == binding);
    assert(!binding->sources.empty() && !binding->guards.empty());
}
