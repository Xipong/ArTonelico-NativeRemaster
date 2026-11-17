#pragma once
#include <cstdint>
// Value-only source-event inputs. No guest RAM access, CPU dependency, hook
// state, mutation policy or lifecycle/scene ownership is implied by a value.
namespace at1::hse_hook_contexts {
struct ResetCall {std::uint32_t actor{},stack_pointer{};std::uint64_t return_address{};};
struct OwnerEntry {std::uint32_t owner{},stack_pointer{};std::uint64_t return_address{};};
struct OwnerPhase {std::uint32_t owner{},stack_pointer{},return_site{};};
struct AppendCall {std::uint32_t cursor{},display{},actor{},stack_pointer{};};
struct FlushCall {std::uint32_t display{},stack_pointer{};std::uint64_t return_address{};};
}
