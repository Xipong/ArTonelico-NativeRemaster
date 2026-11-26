// Passive trace state and implementation; single-TU owner, not a second runtime.
namespace {
std::array<Event, trace_capacity> events{};
Stats stats{};
ClockProbe clock_probe{};
// Polls cannot consume the control reserve. Controls can reclaim even these
// slots; after trace_capacity controls, further controls are explicitly lost.
constexpr std::size_t poll_capacity = trace_capacity/4;
constexpr std::uint64_t clock_sample_every = 64;
struct Loss {
    std::uint64_t poll_coalesced{}, clock_sampled{}, poll_capacity_dropped{},
        control_capacity_dropped{}, poll_evicted{};
} loss{};
struct PollKey {
    std::array<std::uint32_t, 3> arguments{};
    std::uint8_t status{}; // original GetStat reads the handle's byte +1
    bool handle_readable{};
    std::array<bool, 2> output_valid{};
    bool operator==(const PollKey &) const = default;
};
struct PollState {
    bool used{};
    std::uint32_t pc{};
    PollKey key{};
    std::array<std::uint32_t, 2> value{};
    std::uint64_t clock_changes{};
};
// Per phase/handle, not a single last-PC cache: real calls alternate entry/
// return and handles. Replacing cache state only causes extra captures, never
// merges different handles or values. No heap allocation in the producer.
std::array<PollState, 80> poll_states{};
std::size_t next_poll_state{}, retained_polls{};
void snapshot(HandleSnapshot &out, std::uint32_t address) {
    out.address = address;
    out.valid = address && !(address & 3) && address <= kRamSize-out.raw.size();
    if (out.valid) std::memcpy(out.raw.data(), PS2_RAM+address, out.raw.size());
}
enum class TracePhase { game, entry, result };
enum class PollValue { none, scalar, sample_count, time };
struct TracePoint {
    std::uint32_t pc;
    TracePhase phase;
    PollValue value;
    constexpr bool poll() const { return value != PollValue::none; }
    constexpr bool after() const { return phase == TracePhase::result; }
    constexpr unsigned handle_register() const { return after() ? 16 : 4; }
    constexpr unsigned time_register() const { return after() ? 17 : 5; }
    constexpr bool clock() const {
        return after() && (value == PollValue::time || value == PollValue::sample_count);
    }
};
// One source-bound dispatch describes both admission and the wrapper ABI.
// Sorted PCs permit allocation-free lookup without a second polling/return list.
constexpr TracePoint trace_points[] = {
    {0x1482D0, TracePhase::game,   PollValue::none}, // game play
    {0x148348, TracePhase::game,   PollValue::none}, // game control
    {0x148628, TracePhase::game,   PollValue::none}, // game volume
    {0x3A7968, TracePhase::entry,  PollValue::none}, // Stop
    {0x3A7984, TracePhase::result, PollValue::none},
    {0x3A7A58, TracePhase::entry,  PollValue::scalar}, // GetStat
    {0x3A7A74, TracePhase::result, PollValue::scalar},
    {0x3A7DD8, TracePhase::entry,  PollValue::time}, // GetTime
    {0x3A7E0C, TracePhase::result, PollValue::time},
    {0x3A81A8, TracePhase::entry,  PollValue::sample_count}, // GetNumSmpl
    {0x3A81C4, TracePhase::result, PollValue::sample_count},
    {0x3A8770, TracePhase::entry,  PollValue::none}, // SetOutVol
    {0x3A8798, TracePhase::result, PollValue::none},
    {0x3A9120, TracePhase::entry,  PollValue::scalar}, // IsCompleted
    {0x3A913C, TracePhase::result, PollValue::scalar},
    {0x3A93C0, TracePhase::entry,  PollValue::scalar}, // GetLpCnt
    {0x3A93DC, TracePhase::result, PollValue::scalar},
    {0x3A9428, TracePhase::entry,  PollValue::none}, // SetLpFlg
    {0x3A9450, TracePhase::result, PollValue::none},
    {0x3A96B0, TracePhase::entry,  PollValue::none}, // Pause
    {0x3A96D8, TracePhase::result, PollValue::none},
    {0x3AA378, TracePhase::entry,  PollValue::none}, // StartAfs
    {0x3AA3AC, TracePhase::result, PollValue::none},
    {0x3AA4A8, TracePhase::result, PollValue::none}, // StartAfs post-state
};
static_assert([] {
    for (std::size_t i = 0; i < std::size(trace_points); ++i) {
        if (i && trace_points[i - 1].pc >= trace_points[i].pc) return false;
        if (trace_points[i].poll() && trace_points[i].phase == TracePhase::game) return false;
    }
    return true;
}());
const TracePoint *trace_point(std::uint32_t pc) {
    const auto *end = std::end(trace_points);
    const auto *point = std::lower_bound(std::begin(trace_points), end, pc,
        [](const TracePoint &entry, std::uint32_t address) { return entry.pc < address; });
    return point != end && point->pc == pc ? point : nullptr;
}
bool omit_poll(const Cpu &c, const TracePoint &point) {
    const auto pc = point.pc;
    PollKey key{};
    auto &args = key.arguments;
    args[0] = c.r[point.handle_register()].w[0];
    key.handle_readable = args[0] && !(args[0]&3) &&
        args[0] <= kRamSize-HandleSnapshot{}.raw.size();
    if (key.handle_readable) key.status = PS2_RAM[args[0]+1];
    std::array<std::uint32_t, 2> value{};
    if (point.value == PollValue::time) {
        // The real wrapper saves its output arguments in s1/s2. Raw a0/a1/a2
        // after the inner call are not a reconstructed return ABI.
        args[1] = c.r[point.time_register()].w[0];
        args[2] = c.r[point.time_register() + 1].w[0];
        if (point.after()) {
            key.output_valid[0] = word(args[1], value[0]);
            key.output_valid[1] = word(args[2], value[1]);
        }
    } else if (point.after()) value[0] = c.r[2].w[0];
    PollState *state = nullptr;
    for (auto &s : poll_states)
        if (s.used && s.pc == pc && s.key.arguments[0] == args[0]) { state = &s; break; }
    if (!state) {
        for (auto &s : poll_states) if (!s.used) { state = &s; break; }
        if (!state) state = &poll_states[next_poll_state++ % poll_states.size()];
        *state = {};
    }
    const bool same_key = state->used && state->key == key;
    const bool repeat = same_key && state->value == value;
    auto changes = same_key ? state->clock_changes : 0;
    // Only advancing clock payloads are sampled. Status/loop/completion
    // changes, handles, GetTime pointers, readability and first baselines are
    // never sampled. CPU budget/ticker/unrelated registers are not poll keys.
    const bool clock = point.clock();
    const bool advancing = value[0] > state->value[0] && value[1] == state->value[1];
    if (clock && !repeat && !advancing) changes = 0; // rewind/wrap/second-output edge
    const bool sampled = !repeat && same_key && clock && advancing && ++changes % clock_sample_every;
    *state = {true, pc, key, value, changes};
    if (repeat) { ++loss.poll_coalesced; ++stats.dropped; return true; }
    if (sampled) { ++loss.clock_sampled; ++stats.dropped; return true; }
    return false;
}
bool admit(bool poll) {
    if (poll && (retained_polls == poll_capacity || stats.retained == events.size())) {
        ++loss.poll_capacity_dropped; ++stats.dropped; return false;
    }
    if (stats.retained == events.size()) {
        if (!retained_polls) { ++loss.control_capacity_dropped; ++stats.dropped; return false; }
        // Rare full-buffer control admission reclaims the oldest poll, keeping
        // surviving snapshots in ordinal order and the public span contiguous.
        auto first = std::find_if(events.begin(), events.end(), [](const Event &e) {
            const auto *point = trace_point(e.pc);
            return point && point->poll();
        });
        std::move(first+1, events.end(), first);
        --stats.retained; --retained_polls;
        ++loss.poll_evicted; ++stats.dropped;
    }
    if (poll) ++retained_polls;
    return true;
}
}
bool configure_trace(std::string_view sha, ClockProbe probe) {
    stats = {}; loss = {}; poll_states = {};
    next_poll_state = retained_polls = 0;
    stats.enabled = sha == retail_sha256;
    clock_probe = stats.enabled ? probe : nullptr;
    return stats.enabled;
}
void disable_trace() { stats.enabled = false; clock_probe = nullptr; }
Stats trace_stats() { return stats; }
std::span<const Event> trace_events() { return {events.data(), stats.retained}; }
void write_trace_json(std::ostream &out) {
    // Numeric output independent of the caller's formatting flags/locale.
    const auto number = [&](auto value) {
        char text[32]; auto r = std::to_chars(text, text+sizeof text, value);
        out.write(text, r.ptr-text);
    };
    const auto handle = [&](const HandleSnapshot &h) {
        out << "{\"address\":"; number(h.address);
        out << ",\"readable\":" << (h.valid ? "true" : "false") << ",\"raw_hex\":\"";
        if (h.valid) for (auto b : h.raw) { out.put("0123456789abcdef"[b>>4]); out.put("0123456789abcdef"[b&15]); }
        out << "\"}";
    };
    out << "{\"format\":\"at1-adxt-passive-v1\",\"elf_sha256\":\"" << retail_sha256 << "\",\"capacity\":";
    number(trace_capacity); out << ",\"observed\":"; number(stats.observed);
    out << ",\"dropped\":"; number(stats.dropped);
    out << ",\"retained\":"; number(stats.retained);
    out << ",\"capture\":{\"policy\":\"meaningful-polls-v1\",\"poll_capacity\":"; number(poll_capacity);
    out << ",\"clock_sample_every\":"; number(clock_sample_every);
    out << ",\"poll_state_capacity\":"; number(poll_states.size());
    out << "},\"loss\":{\"poll_coalesced\":"; number(loss.poll_coalesced);
    out << ",\"clock_sampled\":"; number(loss.clock_sampled);
    out << ",\"poll_capacity_dropped\":"; number(loss.poll_capacity_dropped);
    out << ",\"control_capacity_dropped\":"; number(loss.control_capacity_dropped);
    out << ",\"poll_evicted\":"; number(loss.poll_evicted);
    out << "},\"events\":[";
    bool comma = false;
    for (const auto &e : trace_events()) {
        if (comma) out.put(',');
        comma = true;
        out << "{\"ordinal\":"; number(e.ordinal); out << ",\"pc\":"; number(e.pc);
        out << ",\"clock\":{\"timeline_valid\":" << (e.clock.timeline_valid ? "true" : "false");
        out << ",\"pipe_valid\":" << (e.clock.pipe_valid ? "true" : "false");
        out << ",\"ee_ticks\":"; number(e.clock.ee_ticks);
        out << ",\"video_frame\":"; number(e.clock.video_frame);
        out << ",\"accepted_frames\":"; number(e.clock.accepted_frames);
        out << ",\"dropped_frames\":"; number(e.clock.dropped_frames);
        out << ",\"played_frames\":"; number(e.clock.played_frames);
        out << ",\"silence_frames\":"; number(e.clock.silence_frames);
        out << ",\"dry_events\":"; number(e.clock.dry_events);
        out << ",\"source_position_frames\":"; number(e.clock.source_position_frames);
        out << ",\"adma\":{\"valid\":" << (e.clock.adma_valid ? "true" : "false");
        out << ",\"epoch\":"; number(e.clock.adma_epoch);
        out << ",\"iop_cycles\":"; number(e.clock.adma_iop_cycles);
        out << ",\"output_frames\":"; number(e.clock.spu_output_frames);
        out << ",\"sink_frames\":"; number(e.clock.spu_sink_frames);
        const auto array = [&](const auto &values) {out.put('[');number(values[0]);out.put(',');number(values[1]);out.put(']');};
        out << ",\"accepted\":"; array(e.clock.adma_accepted);
        out << ",\"consumed\":"; array(e.clock.adma_consumed);
        out << ",\"queued\":"; array(e.clock.adma_queued);
        out << ",\"padding\":"; array(e.clock.adma_padding);
        out << ",\"discarded\":"; array(e.clock.adma_discarded);out.put('}');
        out << "},\"budget\":"; number(e.budget); out << ",\"cri_tick_raw\":"; number(e.cri_tick_raw);
        out << ",\"registers_u32\":[";
        for (unsigned i=0;i<32;++i) { if(i) out.put(','); number(e.registers[i]); }
        out << "],\"game_handles\":[";
        for (unsigned i=0;i<4;++i) { if(i) out.put(','); handle(e.game_handles[i]); }
        out << "],\"argument_handle\":"; handle(e.argument_handle);
        out << ",\"time_outputs\":[";
        for (unsigned i=0;i<2;++i) { if(i) out.put(','); if(e.time_output_valid[i]) number(e.time_outputs[i]); else out << "null"; }
        out << "]}";
    }
    out << "]}\n";
}
void observe(const Cpu &c, std::uint32_t pc) {
    if (!stats.enabled) return;
    const auto *point = trace_point(pc);
    if (!point) return;
    const auto ordinal = stats.observed++;
    const bool poll = point->poll();
    if (poll) { if (omit_poll(c, *point)) return; }
    else poll_states = {}; // control boundary starts fresh poll baselines
    if (!admit(poll)) return;
    auto &e = events[stats.retained++]; e = {};
    if (clock_probe) e.clock = clock_probe();
    e.ordinal = ordinal; e.pc = pc; e.budget = c.budget;
    for (unsigned r = 0; r < 32; ++r) e.registers[r] = c.r[r].w[0];
    word(0x8D4B00, e.cri_tick_raw); // source GetTime's guest ticker, NOT samples/wall time
    for (unsigned i = 0; i < 4; ++i) {
        std::uint32_t address{};
        word(0xC40720+i*4, address); // game-created ADXT handles
        snapshot(e.game_handles[i], address);
    }
    // All post-inner wrapper labels still have the original handle in s0/r16;
    // raw r4 after the guest call is NOT the API handle.
    if (point->phase != TracePhase::game) snapshot(e.argument_handle, c.r[point->handle_register()].w[0]);
    if (point->value == PollValue::time && point->after()) {
        e.time_output_valid[0] = word(c.r[point->time_register()].w[0], e.time_outputs[0]);
        e.time_output_valid[1] = word(c.r[point->time_register() + 1].w[0], e.time_outputs[1]);
    }
}

