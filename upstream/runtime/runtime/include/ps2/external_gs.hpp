#pragma once
// Optional standalone GS. Selection is immutable for a process; empty keeps the native baseline.
namespace ps2 {
bool external_gs_selected();
// Same window/render owner that attached the HWND; call after draining work.
void shutdown_graphics();
}
