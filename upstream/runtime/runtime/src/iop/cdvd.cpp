#include "kernel.hpp"
#include "iop/cdvd.hpp"
#include "iop/read_publication.hpp"
#include "../at1_io_tail.hpp"
#include "load_stats.hpp"

#include "ps2/disc.hpp"
#include "ps2/at1_hitch_history.hpp"

#include "ps2/state.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <cstdio>
#include <condition_variable>
#include <future>
#include <mutex>
#include <thread>
#include <ctime>
#include <memory>

namespace ps2::iop {

namespace kernel {

namespace {

// One host-only read lane. Neither the guest's scheduler/RAM nor any drive
// status is accessible to its worker. A canceled in-flight buffer still
// counts against the single credit until the worker finishes releasing it.
class ReadAhead {
    using Bytes = std::unique_ptr<std::uint8_t[]>;
    struct Request {
        disc::NativeRead source;
        std::uint32_t sector;
        std::size_t bytes;
        std::promise<Bytes> result;
    };
public:
    ~ReadAhead() {
        if (!worker_.joinable()) return;
        {
            std::lock_guard lock(mutex_);
            stop_=true;
        }
        wake_.notify_one();
        worker_.join();
    }

    void begin(const Job &job, disc::NativeRead source = {}) {
        // Keep the original IOP limit even when an EE RPC asks for more.
        // A second scheduled reader never displaces or delays this credit.
        if (result_.valid() || !job.b || job.b > (2u<<20)/disc::kSector) return;
        try {
            const auto bytes=std::size_t(job.b)*disc::kSector;
            if(!source.read && !job.d)source=disc::prepare_sector_read(job.a, job.b);
            if (!source.read) return;
            std::lock_guard lock(mutex_);
            if (busy_) return; // canceled prior work never delays admission
            if (!worker_.joinable()) worker_=std::thread([this] { run(); });
            Request request{std::move(source),job.a,bytes,{}};
            result_=request.result.get_future();
            mount_=request.source.mount;
            job_=job;
            request_.emplace(std::move(request));
            busy_=true;
            wake_.notify_one();
        } catch (const std::exception &) { reset(); } // original scheduled read still owns delivery
    }

    bool matches(const Job &job) const {
        return result_.valid() && job_.kind==job.kind && job_.a==job.a &&
               job_.b==job.b && job_.c==job.c && job_.d==job.d;
    }
    bool movie_ready(const Job &job) const {
        // A restored job or a second reader may have no staging credit.
        // They still observe the same poll sequence during replay.
        return matches(job) ? disc::read_ready(result_) : disc::read_ready(true);
    }
    Bytes take(const Job &job) {
        if (!matches(job)) return {};
        if (!disc::native_read_current(mount_)) {
            reset();
            return {};
        }
        const auto size=std::size_t(job.b)*disc::kSector;
        const cost::Timer time_it(cost::kDisc);
        if (cost::g_on) cost::g_disc_bytes+=size;
        const at1_io_tail::ReadScope trace("disc-cdvd-await",std::uint64_t(job.a)*disc::kSector,size);
        return result_.get(); // the consumer joins here, never before dispatch
    }

    void reset() noexcept {
        // A promise future never joins the worker when its consumer is gone.
        result_={};
    }

private:
    void run() {
        std::unique_lock lock(mutex_);
        while (true) {
            wake_.wait(lock,[this] { return stop_ || request_; });
            if (stop_) return;
            auto request=std::move(*request_);
            request_.reset();
            lock.unlock();
            Bytes bytes;
            std::exception_ptr error;
            try {
                bytes=std::make_unique_for_overwrite<std::uint8_t[]>(request.bytes);
                const hitch_history::Scope read("disc-staged", "native-io", 0,
                    std::uint64_t{request.sector} * disc::kSector, request.bytes, std::chrono::milliseconds(1));
                request.source.read(bytes.get());
            } catch (...) { error=std::current_exception(); bytes.reset(); }
            request.source={};
            lock.lock();
            // The next owner acquiring mutex_ after result publication sees
            // the released staging slot, even if it immediately starts I/O.
            busy_=false;
            if (error) request.result.set_exception(std::move(error));
            else request.result.set_value(std::move(bytes));
        }
    }
    std::mutex mutex_;
    std::condition_variable wake_;
    bool busy_{}, stop_{};
    std::optional<Request> request_;
    std::thread worker_;
    std::future<Bytes> result_;
    std::uint64_t mount_{};
    Job job_{};
} g_read_ahead;

}

void complete_iop_disc_read(const Job &job) {
    if (auto data=await_disc_read(job)) publish_read(job.c,data.get(),std::size_t(job.b)*disc::kSector);
    else read_disc_to_iop(job.a,job.b,job.c);
}

bool movie_read_ready(const Job &job) { return g_read_ahead.movie_ready(job); }
void stage_disc_read(const Job &job) { g_read_ahead.begin(job); }
void stage_disc_read(const Job &job,disc::NativeRead source) { g_read_ahead.begin(job,std::move(source)); }
void discard_disc_read(const Job &job) { if(g_read_ahead.matches(job))g_read_ahead.reset(); }
std::unique_ptr<std::uint8_t[]> await_disc_read(const Job &job) { return g_read_ahead.take(job); }
void set_disc_error(std::uint32_t error) { cdvd::drive.error=error; }
std::uint32_t disc_error() { return cdvd::drive.error; }

std::vector<std::uint8_t> read_disc_file(const std::string &path) {
    // Whole modules and small text files keep their existing host allocation
    // bound. Installed data is read exactly, without optical-disc zero padding.
    constexpr std::uint32_t kMaxFile = 64u << 20;
    std::vector<std::uint8_t> data;
    disc::read_file(path, kMaxFile, data);
    return data;
}

namespace {

void issue_read(const Job &job) {
    schedule(now(), job);
    stage_disc_read(job);
}

}

void install_cdvd() {
    g_read_ahead.reset();
    cdvd::drive = {};
    register_job(kJobCdRead, [](const Job &j) {
        complete_iop_disc_read(j);
        cdvd::finish_read();
    });
    cdvd::install_commands<issue_read>(def);
    cdvd::install_control(def);
    cdvd::install_status(def);
    def("cdvdman", 61, "sceCdStStop", fixed_result<1>);
}

bool cd_busy() { return cdvd::drive.busy; }

}

std::int32_t load_module(const std::string &path, const std::string &args, std::function<void(int, int)> done) {
    std::vector<std::uint8_t> data;
    std::string lower = path;
    for (char &ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (lower.rfind("cdrom", 0) == 0) data = kernel::read_disc_file(path);
    if (data.empty() && lower.rfind("rom0:", 0) != 0) {
        std::fprintf(stderr, "[iop] cannot read module %s\n", path.c_str());
    }
    return load_module_buffer(data, path, args, std::move(done));
}

}

namespace ps2::iop::kernel {

void cdvd_state(ps2::state::Stream &s) {
    if (s.loading()) g_read_ahead.reset();
    s.tag("cdvd");
    s.fields(cdvd::drive.busy, cdvd::drive.callback, cdvd::drive.error);
    s.vec(cdvd::drive.sync_waiters);
}

}
