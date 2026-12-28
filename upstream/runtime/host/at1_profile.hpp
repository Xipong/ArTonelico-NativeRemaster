#pragma once

#ifdef _WIN32
void register_at1_render_trace_target(); // render thread, before starting EE
bool start_at1_ee_cpu_trace();
void write_at1_ee_cpu_trace();
#endif
