from pathlib import Path
import sys


root = Path(sys.argv[1])


def replace(path: str, old: str, new: str) -> None:
    file = root / path
    content = file.read_text(encoding="utf-8")
    if content.count(old) != 1:
        raise ValueError(f"{path} does not contain one copy of {old!r}")
    file.write_text(content.replace(old, new), encoding="utf-8", newline="\n")


replace("tools/windows_private_launch.ps1",
        '            "AT1_VULKAN_DISABLE_TITLE_TIMING_QA",',
        '            "AT1_VULKAN_DISABLE_TITLE_TIMING_QA","AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA",')
path = "tests/live_submission_depth_wgpu.cpp"
replace(path, "#include <cstdlib>\n", "#include <cstdlib>\n#include <cstring>\n#include <span>\n")
replace(path, """namespace {
At1HalDevice""", """namespace ps2::terminal_log {
template<class... Args> void report(const char *, Args...) {}
}

namespace {
At1HalDevice""")
replace(path, """struct LiveStep {
    enum Phase { fence, queue };
    LiveStep(Phase, const char *, std::uint64_t, std::uint64_t, unsigned) {}
};
""", """namespace tail_trace {
using Clock = std::chrono::steady_clock;
std::pair<unsigned,unsigned> range() { return {}; }
template<class... Args> void event(Args...) {}
}
namespace draw_trace {
struct SubmissionAudit {
    void submit(std::span<const At1HalCommandBuffer>) {}
};
SubmissionAudit pending() { return {}; }
}
namespace hitch_history {
template<class... Args> void mark(Args...) {}
}
struct LiveStep {
    enum Phase { fence, queue };
    struct Tail { tail_trace::Clock::time_point begin{}; } tail;
    LiveStep(Phase, const char *, std::uint64_t, std::uint64_t, unsigned) {}
};
struct PayloadPool {
    void clear() {}
    void submitted(At1HalSubmissionIndex) {}
} g_window_payload_pool;
[[noreturn]] void exit_failed_presentation() { std::abort(); }
""")
file = root / path
source = file.read_text(encoding="utf-8")
start = source.index("void check_receipts() {")
end = source.index("\n}\n\nint main()", start)
file.write_text(source[:start] + """void check_prefix_retirement() {
    LiveSubmissions state;
    state.bind_queue();
    state.last = LiveSubmissions::limit();
    state.size = LiveSubmissions::limit();
    state.next = state.size % state.fences.size();
    for (unsigned i=0; i<state.size; ++i) state.fences[i] = i+1;

    state.retire_through(0);
    state.retire_through(state.last+1);
    require(state.completed == 0 && state.size == state.last, "out-of-range fence retired live capacity");
    state.retire_through(1);
    require(state.completed == 1 && state.size == state.last-1, "completed fence did not retire its exact prefix");
    state.retire_through(1);
    require(state.completed == 1 && state.size == state.last-1, "duplicate fence freed another credit");
}
""" + source[end:], encoding="utf-8", newline="\n")
replace(path, """    check_receipts();
""", """    check_prefix_retirement();
    const auto *flag = std::getenv("AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA");
    const bool late_admission = flag && std::strcmp(flag, "1") == 0;
""")
replace(path, """    auto submit = [&](unsigned frame, unsigned copies) {
""", """    auto submit = [&](unsigned frame, unsigned copies, bool admit_after_encode = false) {
""")
replace(path, """        auto cmd = at1HalEncoderFinish(enc, nullptr);
        g_live_submissions.submit(cmd);
""", """        auto cmd = at1HalEncoderFinish(enc, nullptr);
        if (admit_after_encode) g_live_submissions.admit();
        const auto expected = g_live_submissions.last + 1;
        require(g_live_submissions.submit(cmd) == expected, "staging or recording emitted a separate submission");
""")
replace(path, """        g_live_submissions.admit();
        submit(frame, 64);
""", """        const bool overlap = !capture && late_admission;
        if (!overlap) g_live_submissions.admit();
        submit(frame, 64, overlap);
""")
replace(path, """    std::printf("PASS depth=%u digest=%llx peak=%u waits=%llu partial=%llu optional=%u\\n",
                LiveSubmissions::limit(), static_cast<unsigned long long>(digest), peak,""", """    std::printf("PASS depth=%u digest=%llx peak=%u waits=%llu partial=%llu optional=%u overlap=%u\\n",
                LiveSubmissions::limit(), static_cast<unsigned long long>(digest), peak,""")
replace(path, """                static_cast<unsigned long long>(g_live_submissions.partial_retirements.load()), spare);
""", """                static_cast<unsigned long long>(g_live_submissions.partial_retirements.load()),
                spare, unsigned(late_admission));
""")
replace("tests/test_live_submission_depth_wgpu.py",
        """    key = 'AT1_GPU_SUBMISSION_DEPTH_QA'
    env.pop(key, None)
    for value, depth in ((None, 2), ('2', 2), ('3', 3), ('4', 4), ('4x', 2), ('5', 2)):
        result = subprocess.run([binary], check=True, timeout=30, capture_output=True, text=True,
                                env=env if value is None else env | {key: value})
        print(result.stdout + result.stderr)
        proof = re.search(rf'PASS depth={depth} digest=([0-9a-f]+) peak=(\\d+) waits=(\\d+) partial=(\\d+)',
                          result.stdout)
        assert proof and 1 <= int(proof[2]) <= depth
        digests.add(proof[1])
""",
        """    key = 'AT1_GPU_SUBMISSION_DEPTH_QA'
    overlap_key = 'AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA'
    env.pop(key, None)
    env.pop(overlap_key, None)
    cases = ((None, 2, False), ('2', 2, False), ('3', 3, False), ('4', 4, False),
             ('4x', 2, False), ('5', 2, False), ('2', 2, True))
    for value, depth, overlap in cases:
        case_env = env if value is None else env | {key: value}
        if overlap:
            case_env = case_env | {overlap_key: '1'}
        result = subprocess.run([binary], check=True, timeout=30, capture_output=True, text=True,
                                env=case_env)
        print(result.stdout + result.stderr)
        proof = re.search(rf'PASS depth={depth} digest=([0-9a-f]+) peak=(\\d+) waits=\\d+ partial=\\d+ '
                          rf'optional=\\d+ overlap={int(overlap)}', result.stdout)
        assert proof and 1 <= int(proof[2]) <= depth
        digests.add(proof[1])
""")
