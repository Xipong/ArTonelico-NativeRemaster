// Linux/Vulkan component benchmark. Link this same executable against each
// build of libat1_vulkan.so. Include the writer and whole-turn measurements
// when comparing reads under concurrent staging and a real queue submission.
#include <at1/vulkan.h>
#include <algorithm>
#include <barrier>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <numeric>
#include <stdexcept>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;

static double elapsed_ns(Clock::time_point start) {
    return std::chrono::duration<double, std::nano>(Clock::now() - start).count();
}

static double cpu_ns() {
    timespec sample{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &sample) != 0)
        throw std::runtime_error("thread CPU clock unavailable");
    return double(sample.tv_sec) * 1e9 + sample.tv_nsec;
}

static void summarize(const char *name, std::vector<double> rows) {
    std::sort(rows.begin(), rows.end());
    const auto percentile = [&](unsigned p) { return rows[(rows.size() - 1) * p / 100]; };
    const double mean = std::accumulate(rows.begin(), rows.end(), 0.) / rows.size();
    std::printf("%s n=%zu mean_ns=%.1f p50_ns=%.1f p95_ns=%.1f p99_ns=%.1f max_ns=%.1f\n",
                name, rows.size(), mean, rows[rows.size() / 2], percentile(95), percentile(99), rows.back());
}

int main() {
    constexpr unsigned turns = 120, queries = 4096;
    std::vector<std::uint8_t> upload(2U << 20, 138);
    auto instance = at1VkCreateInstance(nullptr);
    auto device = at1VkCreateDevice(instance, nullptr);
    if (!device) throw std::runtime_error("Vulkan device unavailable");
    auto desc = AT1_VK_BUFFER_DESCRIPTOR_INIT;
    desc.size = upload.size();
    desc.usage = At1VkBufferUsage_CopyDst;
    auto buffer = at1VkDeviceCreateBuffer(device, &desc);
    if (!buffer) throw std::runtime_error("upload destination unavailable");

    std::barrier gate(2);
    std::vector<double> reader_wall, reader_cpu, submission_wall, turn_wall;
    auto writer = std::thread([&] {
        for (unsigned turn = 0; turn < turns; ++turn) {
            gate.arrive_and_wait();
            const auto start = Clock::now();
            for (unsigned row = 0; row < 4; ++row)
                at1VkUploadBuffer(device, buffer, 0, upload.data(), upload.size());
            const auto submitted = at1VkSubmit(device, 0, nullptr);
            if (!submitted || !at1VkDevicePoll(device, true, &submitted))
                throw std::runtime_error("upload failed to complete");
            submission_wall.push_back(elapsed_ns(start));
            gate.arrive_and_wait();
        }
    });
    std::uint64_t seen = 0;
    for (unsigned turn = 0; turn < turns; ++turn) {
        gate.arrive_and_wait();
        const auto start = Clock::now();
        const auto cpu = cpu_ns();
        for (unsigned i = 0; i < queries; ++i) {
            const auto prefix = at1VkDeviceGetCompletedSubmissionIndex(device);
            if (prefix < seen) throw std::runtime_error("completed timeline moved backwards");
            seen = prefix;
        }
        reader_cpu.push_back((cpu_ns() - cpu) / queries);
        reader_wall.push_back(elapsed_ns(start) / queries);
        gate.arrive_and_wait();
        turn_wall.push_back(elapsed_ns(start));
    }
    writer.join();
    if (at1VkDeviceGetCompletedSubmissionIndex(device) != turns)
        throw std::runtime_error("unexpected completed timeline at teardown");
    summarize("prefix_wall_per_call", reader_wall);
    summarize("prefix_thread_cpu_per_call", reader_cpu);
    summarize("upload_submit_completion", submission_wall);
    summarize("joint_turn_wall", turn_wall);
    at1VkBufferRelease(buffer);
    at1VkDeviceRelease(device);
    at1VkInstanceRelease(instance);
}
