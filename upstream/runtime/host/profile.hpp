#pragma once

#include <cstdint>

void start_profile(std::uint64_t from_frame);
void write_profile(const char *path);

#ifdef _WIN32
bool start_at1_ee_cpu_trace();
void write_at1_ee_cpu_trace();
#endif
