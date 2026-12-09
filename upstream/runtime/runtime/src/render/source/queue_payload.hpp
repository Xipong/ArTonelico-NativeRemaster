#pragma once
#include "../queue.hpp"
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace ps2::renderer::source {

template<class T>
std::uint64_t reserve_fifo_payload(queue::Message message,T &&value) {
    using U=std::decay_t<T>;
    static_assert(std::is_nothrow_assignable_v<U &,T &&>);
    auto &ring=queue::render();
    auto &slot=ring.prepare_operand<U>();
    const auto receipt=ring.defer_post(message);
    if(!receipt)throw std::logic_error("native render queue has not started");
    slot=std::forward<T>(value);
    return receipt;
}

template<class T>
void post_fifo_payload(queue::Message message,T &&value) {
    const auto receipt=reserve_fifo_payload(message,std::forward<T>(value));
    queue::render().finish_deferred(receipt);
}

} // namespace ps2::renderer::source
