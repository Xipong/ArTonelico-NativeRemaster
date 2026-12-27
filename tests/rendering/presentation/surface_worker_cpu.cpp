#include "surface_worker.hpp"
#include "submission_turns.hpp"

#include <cassert>
#include <semaphore>

using ps2::renderer::gpu::SurfaceWorker;
static std::binary_semaphore entered(0), proceed(0);
static std::counting_semaphore<> wakes(0);
static At1VkTexture image=reinterpret_cast<At1VkTexture>(17);
static unsigned releases{};
static bool malformed{};
static std::thread::id release_owner;
static At1VkSurface replacement = reinterpret_cast<At1VkSurface>(19);
static At1VkSurface old_surface{};
static At1VkSurfaceConfiguration observed_config{};
static auto present_status=At1VkStatus_Outdated;
static auto acquisition_status=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal;

extern "C" void at1VkSurfaceGetCurrentTexture(At1VkSurface,At1VkBool wait,At1VkSurfaceTexture *out) {
    assert(wait);
    entered.release();
    proceed.acquire();
    out->status=acquisition_status;
    const bool success=acquisition_status==At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal ||
                       acquisition_status==At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    out->texture=(success!=malformed) ? image : nullptr;
}
extern "C" At1VkStatus at1VkSurfacePresent(At1VkSurface) {
    entered.release();
    proceed.acquire();
    return present_status;
}
extern "C" void at1VkTextureRelease(At1VkTexture texture) {
    assert(texture==image);
    release_owner=std::this_thread::get_id();
    ++releases;
}

extern "C" void at1VkSurfaceConfigurePreservingContents(At1VkSurface, const At1VkSurfaceConfiguration *config) {
    observed_config = *config;
    entered.release();
    proceed.acquire();
}
extern "C" void at1VkSurfaceRelease(At1VkSurface surface) {
    assert(surface == old_surface);
    entered.release();
    proceed.acquire();
}
extern "C" At1VkSurface at1VkCreateSurface(At1VkInstance, const At1VkSurfaceDescriptor *descriptor) {
    assert(descriptor->kind == At1VkNativeSurfaceKind_Win32);
    return replacement;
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
    assert(worker.busy() && !worker.take_image() && !worker.drawable_ready() && !worker.take_failed_acquisition());
    worker.retire_receipt(); // hiding must return even while acquire is blocked
    worker.acquire(surface); // restore reuses the outstanding native acquisition
    proceed.release();
    wakes.acquire();
    assert(worker.drawable_ready() && !worker.take_failed_acquisition());
    const auto acquired=worker.take_image();
    assert(acquired && acquired->image.texture==image && !worker.take_image());

    worker.begin_submission(surface,image);
    // Native command recording may still be blocked before a fence exists.
    // The source thread returned and WSI retains the acquired drawable.
    assert(!worker.admission() && worker.busy() && !worker.can_update() && !entered.try_acquire());
    SurfaceWorker::admitted(42,&worker);
    assert(worker.admission()==42);
    // The submit driver still owns this drawable. The source caller already
    // returned, and WSI must not call Present until the accepted receipt.
    assert(worker.busy() && releases==0 && !entered.try_acquire() && !worker.take_completion());
    const auto accepted=SurfaceWorker::Clock::now();
    worker.accepted(accepted,1234);
    entered.acquire();
    assert(worker.busy() && !worker.take_completion() && releases==0);
    proceed.release();
    wakes.acquire();
    const auto receipt=worker.take_completion();
    assert(receipt && receipt->status==At1VkStatus_Outdated && receipt->native_record_cpu_ns==1234 && receipt->submitted==accepted && receipt->submitted<=receipt->returned && !receipt->retired && releases==1 && !worker.take_completion());

    present_status=At1VkStatus_Success;
    worker.acquire(surface);
    entered.acquire();
    proceed.release();
    wakes.acquire();
    worker.retire_receipt(); // a ready drawable is also retained across suspend
    assert(worker.take_image()->image.texture==image && releases==1);
    worker.begin_submission(surface,image);
    SurfaceWorker::admitted(43,&worker);
    worker.accepted(SurfaceWorker::Clock::now()); // the submit owner dispatches the drawable
    assert(worker.admission()==43);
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
    // A concurrent resize cannot consume the error as an obsolete image.
    assert(!worker.can_update() && !worker.take_image());
    const auto timeout=worker.take_failed_acquisition();
    assert(timeout && timeout->image.status==acquisition_status && !timeout->image.texture && releases==2);
    assert(!worker.take_failed_acquisition() && !worker.drawable_ready());
    wakes.acquire(); // timeout
    for (const auto status:{At1VkSurfaceGetCurrentTextureStatus_Outdated,
                            At1VkSurfaceGetCurrentTextureStatus_Lost,
                            At1VkSurfaceGetCurrentTextureStatus_Error,
                            At1VkSurfaceGetCurrentTextureStatus_Occluded}) {
        acquisition_status=status;
        worker.acquire(surface);
        entered.acquire();
        proceed.release();
        wakes.acquire();
        assert(!worker.can_update() && !worker.drawable_ready() && !worker.take_image());
        const auto failure=worker.take_failed_acquisition();
        assert(failure && failure->image.status==status && !failure->image.texture);
        assert(worker.can_update() && !worker.take_failed_acquisition() && !worker.take_image());
    }
    acquisition_status=At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
    worker.acquire(surface);
    proceed.release();
    entered.acquire();
    worker.wait();
    assert(worker.drawable_ready() && !worker.take_failed_acquisition());
    worker.discard_acquisition();
    worker.wait();
    assert(!worker.take_image() && releases==3);
    acquisition_status=At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal;
    wakes.acquire(); // acquired, then discarded
    wakes.acquire(); // discard returned

    // A resize arriving during acquire preserves the source thread and the
    // single drawable limit. The stale image is released on the WSI thread.
    worker.acquire(surface);
    entered.acquire();
    assert(!worker.can_update());
    proceed.release();
    wakes.acquire();
    assert(worker.can_update() && worker.drawable_ready());
    auto config = AT1_VK_SURFACE_CONFIGURATION_INIT;
    config.width = 1224; config.height = 768;
    worker.configure(surface, config);
    config.width = 640;
    entered.acquire();
    assert(releases==4 && observed_config.width==1224 && observed_config.height==768);
    assert(worker.busy() && !worker.can_update() && !worker.take_image());
    worker.acquire(surface);
    proceed.release();
    wakes.acquire();

    old_surface = surface;
    worker.replace(surface, nullptr, {At1VkNativeSurfaceKind_Win32, nullptr, nullptr, 1});
    entered.acquire(); // old surface final retirement can block in the driver
    assert(worker.replacing() && !worker.can_update() && !worker.take_replacement());
    proceed.release();
    wakes.acquire();
    assert(worker.replacing() && worker.take_replacement()==replacement && !worker.replacing());
    assert(worker.can_update() && !worker.take_replacement());

    // Shutdown drains an already scheduled drawable even when native command
    // recording has not yet produced its fence and the panel was suspended.
    worker.acquire(surface);
    entered.acquire();
    proceed.release();
    worker.wait();
    assert(worker.take_image()->image.texture==image);
    worker.begin_submission(surface,image);
    worker.retire_receipt();
    assert(!worker.can_update() && !worker.admission());
    std::binary_semaphore draining(0),drained(0);
    std::thread shutdown([&] {
        draining.release();
        worker.wait();
        drained.release();
    });
    draining.acquire();
    assert(!drained.try_acquire());
    SurfaceWorker::admitted(44,&worker);
    assert(!drained.try_acquire());
    worker.accepted(SurfaceWorker::Clock::now());
    entered.acquire();
    assert(!drained.try_acquire() && !worker.can_update());
    proceed.release();
    drained.acquire();
    shutdown.join();
    const auto final=worker.take_completion();
    assert(final && final->retired && worker.admission()==44 &&
           releases==5 && worker.can_update());

    // A malformed native response cannot enter the recorder. A stray handle
    // must be released on WSI before reporting failure to the graphics owner.
    malformed=true;
    for (const auto status:{At1VkSurfaceGetCurrentTextureStatus_SuccessOptimal,
                            At1VkSurfaceGetCurrentTextureStatus_SuccessSuboptimal,
                            At1VkSurfaceGetCurrentTextureStatus_Lost}) {
        acquisition_status=status;
        worker.acquire(surface);
        entered.acquire();
        proceed.release();
        worker.wait();
        assert(!worker.can_update() && !worker.take_image() && !worker.drawable_ready());
        const auto failure=worker.take_failed_acquisition();
        const bool lost=status==At1VkSurfaceGetCurrentTextureStatus_Lost;
        assert(failure && !failure->image.texture &&
               failure->image.status==(lost ? status : At1VkSurfaceGetCurrentTextureStatus_Error));
        assert(releases==5u+lost && release_owner!=std::this_thread::get_id() && worker.can_update());
    }
}
