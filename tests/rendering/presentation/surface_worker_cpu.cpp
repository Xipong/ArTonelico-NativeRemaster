#include "surface_worker.hpp"
#include "submission_turns.hpp"

#include <cassert>
#include <semaphore>

using ps2::renderer::gpu::SurfaceWorker;
static std::binary_semaphore entered(0), proceed(0);
static std::counting_semaphore<> wakes(0);
static At1VkTexture image=reinterpret_cast<At1VkTexture>(17);
static unsigned releases{};
static auto present_status=At1VkStatus_Outdated;
static auto acquisition_status=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal;

extern "C" void at1VkSurfaceGetCurrentTexture(At1VkSurface,At1VkBool wait,At1VkSurfaceTexture *out) {
    assert(wait);
    entered.release();
    proceed.acquire();
    out->status=acquisition_status;
    out->texture=acquisition_status==At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal ? image : nullptr;
}
extern "C" At1VkStatus at1VkSurfacePresent(At1VkSurface) {
    entered.release();
    proceed.acquire();
    return present_status;
}
extern "C" void at1VkTextureRelease(At1VkTexture texture) {
    assert(texture==image);
    ++releases;
}

void saturated_queue() {
    using Turns=ps2::renderer::gpu::SubmissionTurns;
    using Work=Turns::Work;
    for (auto delayed:{Work::source,Work::visual}) {
        const auto other=delayed==Work::source ? Work::visual : Work::source;
        Turns turns;
        assert(!turns.admit(delayed,0));
        assert(!turns.admit(other,1));
        assert(turns.admit(delayed,1));
        assert(turns.admit(other,1));
        assert(!turns.admit(delayed,0));
        assert(turns.admit(other,2) && turns.admit(delayed,1));
        assert(!turns.admit(delayed,0));
        turns.cancel(delayed);
        assert(turns.admit(other,1));
        // Both recorders saw a full queue. Even if the first waiter polls
        // again immediately, it cannot take the peer's following credit.
        assert(!turns.admit(delayed,0) && !turns.admit(other,0));
        assert(turns.admit(delayed,1));
        assert(!turns.admit(delayed,1) && turns.admit(other,1));
        assert(turns.admit(delayed,1));
    }
}

int main() {
    saturated_queue();
    SurfaceWorker worker([] {wakes.release();});
    auto surface=reinterpret_cast<At1VkSurface>(13);
    worker.acquire(surface);
    entered.acquire();
    assert(worker.busy() && !worker.take_image());
    worker.retire_receipt(); // hiding must return even while acquire is blocked
    worker.acquire(surface); // restore reuses the outstanding native acquisition
    proceed.release();
    wakes.acquire();
    const auto acquired=worker.take_image();
    assert(acquired && acquired->image.texture==image && !worker.take_image());

    worker.present(surface,image);
    entered.acquire();
    assert(worker.busy() && !worker.take_completion() && releases==0);
    proceed.release();
    wakes.acquire();
    const auto receipt=worker.take_completion();
    assert(receipt && receipt->status==At1VkStatus_Outdated && !receipt->retired && releases==1 && !worker.take_completion());

    present_status=At1VkStatus_Success;
    worker.acquire(surface);
    entered.acquire();
    proceed.release();
    wakes.acquire();
    worker.retire_receipt(); // a ready drawable is also retained across suspend
    assert(worker.take_image()->image.texture==image && releases==1);
    worker.present(surface,image);
    entered.acquire();
    const auto hidden=SurfaceWorker::Clock::now();
    worker.retire_receipt(); // a blank scanout can retire input with Present still blocked
    assert(worker.busy() && !worker.take_completion());
    proceed.release();
    wakes.acquire();
    const auto late=worker.take_completion();
    assert(late && late->retired && late->status==At1VkStatus_Success && late->returned>=hidden);
    assert(releases==2 && !worker.take_completion());

    acquisition_status=At1VkSurfaceGetCurrentTextureStatus_Timeout;
    worker.acquire(surface);
    proceed.release();
    entered.acquire();
    worker.wait();
    const auto timeout=worker.take_image();
    assert(timeout && !timeout->image.texture && releases==2);
    acquisition_status=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal;
    worker.acquire(surface);
    proceed.release();
    entered.acquire();
    worker.wait();
    worker.discard_acquisition();
    assert(!worker.take_image() && releases==3);
}
