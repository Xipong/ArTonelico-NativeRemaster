"""Apply the existing workload observer to the display subsystem's owners."""
from pathlib import Path

DISPLAY = Path('upstream/runtime/runtime/src/render/gpu/display')
DISPLAY_OWNERS = tuple(DISPLAY / name for name in (
    'device.cpp', 'surface.cpp', 'presentation.cpp', 'state.cpp', 'state.hpp'))


def transform_display(sources, software, transform):
    """Validate the complete observer before returning any changed source.

    The same observer transform serves historical single-file renderers and
    current owners. Its temporary joined input is never compiled or written.
    Shared observer state is declared in the private display header.
    """
    marker = '\n// AT1_WORKLOAD_DISPLAY_OWNER:'
    namespace = 'namespace ps2::renderer::gpu {'
    marked_namespace = 'namespace ps2::renderer::gpu /* workload owner */ {'
    joined = namespace + '\n}\n'
    for path in DISPLAY_OWNERS[:-1]:
        joined += marker + path.name + '\n' + sources[path].replace(namespace, marked_namespace)
    observed = transform('gpu', joined, software)
    parts = observed.split(marker)
    if len(parts) != len(DISPLAY_OWNERS):
        raise ValueError('Unsupported display owner boundaries')
    result = {}
    for part in parts[1:]:
        name, text = part.split('\n', 1)
        result[DISPLAY / name] = text.replace(marked_namespace, namespace)
    header = sources[DISPLAY_OWNERS[-1]]
    header = '#include "../../../../../host/retail_workload_clock.hpp"\n' + header
    header += r'''
namespace ps2::renderer::gpu::detail {
inline std::uint64_t workload_visual_completed{};
inline bool workload_queue_timing() {
    static const bool enabled=[] {
        const auto *value=std::getenv("AT1_VK_QUEUE_TIMING");
        return value && std::strcmp(value,"1")==0;
    }();
    return enabled;
}
extern present_capture::Capture g_replay_output_capture;
extern const bool g_replay_every_output;
extern const char *g_replay_output_directory;
extern const std::vector<unsigned long long> g_replay_output_indices;
}
'''
    result[DISPLAY_OWNERS[-1]] = header
    return result
