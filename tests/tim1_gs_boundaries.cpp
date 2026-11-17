#include "gs/gs.hpp"
#include <stdexcept>
namespace ps2 {std::uint64_t now(){throw std::runtime_error("unexpected scheduler");}std::uint64_t frame_count(){return 0;}std::uint64_t scheduled_at(int){throw std::runtime_error("unexpected scheduler");}void schedule(int,std::uint64_t,std::function<void()>){throw std::runtime_error("unexpected scheduler");}}
namespace ps2::hw {void intc_raise(unsigned){throw std::runtime_error("unexpected interrupt");}}
namespace ps2::vu {unsigned g_trace_vu1_pc=0;void trace_dump(const char*){throw std::runtime_error("unexpected VU trace");}}
namespace ps2::gs::queue {bool active(){return false;}}
namespace ps2 {Options g_options;}
namespace ps2::gs::external {bool selected(){return false;}void validate(){throw std::runtime_error("unexpected external GS");}}
