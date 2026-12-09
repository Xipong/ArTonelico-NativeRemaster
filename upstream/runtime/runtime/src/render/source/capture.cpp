#include "internal.hpp"
#include "queue_payload.hpp"
#include "ps2/at1_hitch_history.hpp"
#include "ps2/system.hpp"
#include <atomic>
#include <exception>
#include <thread>
#include <utility>

namespace ps2::renderer::source {

// Capture publication and guest-byte observation are separate obligations.
// The ordered marker retains the request even if its source owner no longer
// holds a receipt. A partially recorded capture keeps the selected raster.
struct NativeCaptureBytes final : ::at1::display_resources::CaptureByteReceipt {
    const std::uint64_t frame;
    const unsigned first,count;
    const std::thread::id owner=std::this_thread::get_id();
    NativeCaptureBytes(unsigned first,unsigned count):frame(frame_count()),first(first),count(count) {}
private:
    ::at1::display_resources::CapturedBytes result;
    std::atomic<std::uint32_t> done{};
    std::exception_ptr error;
public:
    bool published() const noexcept override {return done.load(std::memory_order_acquire)!=0;}
    ::at1::display_resources::CapturedBytes await_bytes() const override {
        if(auto state=done.load(std::memory_order_acquire);!state) {
            const bool ee=std::this_thread::get_id()==owner;
            const hitch_history::Scope capture("capture-source-wait",ee ? "ee" : "capture",
                ee ? frame_count() : frame,first,count);
            do {
                done.wait(state,std::memory_order_acquire);
                state=done.load(std::memory_order_acquire);
            } while(!state);
        }
        if(error)std::rethrow_exception(error);
        return result;
    }
    // Only the render owner completes this immutable numeric receipt.
    void complete(const ::at1::display_resources::CapturedTiles &value,std::exception_ptr failure) noexcept {
        result={value.storage,value.offset,value.length};
        error=std::move(failure);
        done.store(1,std::memory_order_release);
        done.notify_all();
    }
};
struct NativeCaptureRequest final : ::at1::display_resources::CaptureReceipt {
    explicit NativeCaptureRequest(const ::at1::display_resources::CaptureSpan &span):source(span),
        bytes(std::make_shared<NativeCaptureBytes>(span.first_tile,span.count)) {}
    const ::at1::display_resources::CaptureSpan source;
    const std::shared_ptr<NativeCaptureBytes> bytes;
    std::uint64_t position{}; // EE publication frontier, not the later join position
    ::at1::display_resources::RasterLease selected;
    std::uint64_t layout{};
    ::at1::display_resources::CapturedTiles result;

    bool published() const noexcept override {return bytes->published();}
    ::at1::display_resources::CapturedTiles await() const override {
        // Acquire the source publication before reading its raster. The
        // byte-only readers never touch this request or retain its raster.
        (void)bytes->await_bytes();
        return result;
    }
    std::shared_ptr<const ::at1::display_resources::CaptureByteReceipt> guest_bytes() const override {return bytes;}
};

std::shared_ptr<NativeCaptureRequest> publish_native_capture(const ::at1::display_resources::CaptureSpan &source) {
    auto request=std::make_shared<NativeCaptureRequest>(source);
    const auto receipt=reserve_fifo_payload({queue::kNativeCapture,0,0},request);
    auto &ring=queue::render();
    request->position=ring.producer_position();
    observed_work_end=receipt;
    ring.finish_deferred(receipt);
    ring.flush();
    return request;
}

// A continuation is a consumer-owned observation. Even if EE publishes all
// tile spans before any rendering, adjacent markers can reuse the same
// immutable suffix. Every intervening logical command or layout change
// separates the two observations, including held work and source seals.
struct CaptureContinuation {
    std::uint64_t position{},layout{};
    std::weak_ptr<const ::at1::display_resources::DisplayResources> resources;
    ::at1::display_resources::SurfaceId color;
    unsigned next_tile{};
    std::size_t next_offset{};
    std::weak_ptr<const ::at1::display_resources::CapturePixels> pixels;
    std::weak_ptr<const gpu::hw::CapturedSceneColor> raster;

    bool reuse(NativeCaptureRequest &request,std::uint64_t current_layout) const {
        const auto &source=request.source;
        if(!source.first_tile || source.first_tile!=next_tile ||
           source.color!=color || source.resources!=resources.lock() ||
           request.position!=position+1 || current_layout!=layout)return false;
        const auto storage=pixels.lock();
        const auto image=source.retain_raster ? raster.lock() : nullptr;
        if(!storage || (source.retain_raster && !image))return false;
        request.layout=current_layout;
        request.result={storage,image,next_offset,source.count*::at1::backdrop::tile_bytes};
        return true;
    }
    void remember(const NativeCaptureRequest &request) {
        const auto next=request.source.first_tile+request.source.count;
        if(next>=::at1::backdrop::tile_count || !request.result.storage) {
            *this={};
            return;
        }
        *this={request.position,request.layout,request.source.resources,request.source.color,next,
            request.result.offset+request.result.length,request.result.storage,request.result.raster};
    }
};

std::shared_ptr<const ::at1::display_resources::CaptureReceipt>
issue_native_capture(const ::at1::display_resources::CaptureSpan &source) {
    if(!gpu_on() || !source.valid())return {};
    if(!queue::active()) {
        return std::make_shared<::at1::display_resources::ReadyCapture>(gpu::capture_span(source));
    }
    if(queue::role()!=queue::Role::Emulation)return {};
    finish_field_placements();
    return publish_native_capture(source);
}

// Synchronous API for explicit observers and single-threaded fixtures.
::at1::display_resources::CapturedTiles capture_native_color(const ::at1::display_resources::CaptureSpan &source) {
    const auto request=issue_native_capture(source);
    if(!request)return {};
    return request->await();
}
gpu::SourceProgress consume_native_capture(const queue::Header &header,SourceDeadline deadline) {
    if(header.bytes || header.arg1)throw std::logic_error("invalid native capture marker");
    auto &slot=queue::render().front_operand<std::shared_ptr<NativeCaptureRequest>>();
    auto request=slot;
    if(!request)throw std::logic_error("missing native capture owner");
    static CaptureContinuation last; // render owner only
    std::exception_ptr error;
    try {
        if(header.arg0)throw std::logic_error("native capture overtook an unfinished transfer");
        if(gpu_on()) {
            const auto layout=authored_scene::layout.load(std::memory_order_acquire);
            if(!request->layout && last.reuse(*request,layout)) {
                // Same ordered source, no new GPU work or EE join.
            } else {
                if(!request->layout)request->layout=layout;
                const auto progress=gpu::capture_span_until(request->source,request->selected,request->result,deadline);
                if(progress!=gpu::SourceProgress::complete)return progress;
            }
        }
        last.remember(*request);
    } catch(...) {
        last={};
        error=std::current_exception();
    }
    slot.reset();
    request->selected.reset();
    request->bytes->complete(request->result,std::move(error));
    return gpu::SourceProgress::complete;
}

} // namespace ps2::renderer::source
