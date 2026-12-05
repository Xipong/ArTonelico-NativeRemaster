#include "surface_worker.hpp"
#include "submission_turns.hpp"

#include <cassert>
#include <semaphore>

using ps2::renderer::gpu::SurfaceWorker;
static std::binary_semaphore entered(0), proceed(0);
static std::counting_semaphore<> wakes(0);
static At1VkTexture image=reinterpret_cast<At1VkTexture>(17);
static unsigned releases{};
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
    return At1VkStatus_Outdated;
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
    }
}

int main() {
    saturated_queue();
    SurfaceWorker worker([] {wakes.release();});
    auto surface=reinterpret_cast<At1VkSurface>(13);
    worker.acquire(surface);
    entered.acquire();
    assert(worker.busy() && !worker.take_image());
    worker.acquire(surface); // the same outstanding wait is still sufficient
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
    assert(receipt && receipt->status==At1VkStatus_Outdated && releases==1 && !worker.take_completion());

    acquisition_status=At1VkSurfaceGetCurrentTextureStatus_Timeout;
    worker.acquire(surface);
    proceed.release();
    entered.acquire();
    worker.wait();
    const auto timeout=worker.take_image();
    assert(timeout && !timeout->image.texture && releases==1);
    acquisition_status=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal;
    worker.acquire(surface);
    proceed.release();
    entered.acquire();
    worker.wait();
    worker.discard_acquisition();
    assert(!worker.take_image() && releases==2);
}
