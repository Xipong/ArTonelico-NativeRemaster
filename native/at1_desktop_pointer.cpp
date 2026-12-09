#include "input/desktop/coordinator.hpp"
#include "desktop_pointer.hpp"

namespace ps2::at1_desktop_pointer {
Coordinator &session() {
    static Coordinator coordinator(desktop_input::pointer_bridge(),at1_dialogue_pointer::session());
    return coordinator;
}
} // namespace ps2::at1_desktop_pointer
