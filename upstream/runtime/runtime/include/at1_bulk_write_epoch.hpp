#pragma once
#include <atomic>
#include <cstdint>
#include <limits>
namespace ps2::at1_bulk_write_epoch {
// Partial foreign-writer invalidation, NOT an exclusive RAM-ownership token.
// No production caller enables this observer. Active scopes contain no RAM pointers.
namespace detail {
inline std::atomic<bool> enabled{false},exhausted{false};
inline std::atomic<std::uint64_t> epoch{1},writers{0};
inline bool increment(std::atomic<std::uint64_t>&value) noexcept {
 auto old=value.load();
 for(;;){if(old==std::numeric_limits<std::uint64_t>::max()){exhausted.store(true);return false;}
  if(value.compare_exchange_weak(old,old+1))return true;}
}
}
// Caller MUST externally quiesce all instrumented writers, including scopes
// begun while disabled, before changing configuration. The inactive fast path
// intentionally does not count such scopes; atomics cannot infer their lifetime.
inline void configure_at_quiescent_boundary(bool on=false) noexcept {
 detail::enabled.store(false);
 if(!detail::increment(detail::epoch))return;
 detail::enabled.store(on&&!detail::exhausted.load());
}
class Write {
 bool tracked_{};
public:
 explicit Write(bool has_bytes=true) noexcept {
  if(!has_bytes||!detail::enabled.load()||detail::exhausted.load())return;
  tracked_=detail::increment(detail::writers);
  if(tracked_)detail::increment(detail::epoch);
 }
 ~Write(){if(tracked_){detail::increment(detail::epoch);detail::writers.fetch_sub(1);}}
 Write(const Write&)=delete;Write&operator=(const Write&)=delete;
};
inline std::uint64_t snapshot() noexcept {
 if(!detail::enabled.load()||detail::exhausted.load()||detail::writers.load())return 0;
 const auto value=detail::epoch.load();
 if(detail::writers.load()||detail::epoch.load()!=value||!detail::enabled.load()||detail::exhausted.load())return 0;
 return value;
}
inline bool unchanged(std::uint64_t stamp) noexcept {return stamp&&snapshot()==stamp;}
}
