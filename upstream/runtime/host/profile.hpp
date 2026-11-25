#pragma once

#include <cstdint>

void start_profile(std::uint64_t from_frame);
void write_profile(const char *path);

#ifdef _WIN32
void register_at1_render_trace_target(); // window thread, before starting EE
bool start_at1_ee_cpu_trace();
void write_at1_ee_cpu_trace();
#endif
