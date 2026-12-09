#pragma once

// White-box UI fixtures use the private declarations and link the production
// translation units separately. These aliases never enter the public API.
#include "../native/ui/text/internal.hpp"
#include "../native/ui/text/labels.hpp"
#include "../native/at1_retail_elf.hpp"
#include "../native/at1_text_heap.hpp"
#include "ps2/memory.hpp"

#include <cstring>
#include <fstream>
#include <stdexcept>

namespace ps2::at1_ui_text {
using namespace detail;
}

