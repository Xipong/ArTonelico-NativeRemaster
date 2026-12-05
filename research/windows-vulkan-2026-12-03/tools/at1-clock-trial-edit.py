from pathlib import Path
import sys


def replace(path, before, after):
    source = path.read_text()
    if source.count(before) != 1:
        raise ValueError(f"Expected a single match in {path} for {before!r}")
    path.write_text(source.replace(before, after))


if sys.argv[1] == 'test':
    test = Path('tests/host_presentation_cpu.cpp')
    replace(test, 'void cap_publication_without_completion() {', '''void original_deadline_recovers_after_late_admission() {
    hp::Boundary scheduler;
    constexpr auto period=16'666'666ns;
    constexpr std::uint64_t epoch=1;
    const auto first=zero+100ms;
    const auto second=first+period;
    const auto third=second+period;

    scheduler.configure(60);
    // A previous menu redraw owns an ordinary slot, while the first original
    // already has its own deadline from the running game clock.
    assert(scheduler.begin(first-1ms));
    assert(scheduler.original_deadline(first,period,epoch)==first);
    assert(!scheduler.begin_original(first,period,epoch,first-1ns));
    assert(scheduler.begin_original(first,period,epoch,first));

    assert(scheduler.begin_original(second,period,epoch,second+12ms));
    assert(!scheduler.ready(third));
    assert(scheduler.original_deadline(third,period,epoch)==third);
    assert(scheduler.begin_original(third,period,epoch,third));

    scheduler.configure(30);
    assert(scheduler.begin(first-1ms));
    assert(scheduler.original_deadline(first,period,epoch)>first);
    assert(!scheduler.begin_original(first,period,epoch,first));
}

void cap_publication_without_completion() {''')
    replace(test, '    phase_stall_and_live_change();\n',
            '    phase_stall_and_live_change();\n    original_deadline_recovers_after_late_admission();\n')
    fixture = Path('tests/rendering/presentation/gpu_present_slow_fixture.hpp')
    replace(fixture, '    const auto due=first+period+100us;',
            '    const auto due=first+period+4ms;')
elif sys.argv[1] == 'source':
    presentation = Path('upstream/runtime/host/presentation.hpp')
    replace(presentation, '        original_epoch_.store(0,std::memory_order_relaxed);\n        deadline_write_',
            '        deadline_write_')
    replace(presentation, '''    // Equal-nominal originals follow the EE's existing audio-steered stamp.
    // Bound adjacent admissions by its fastest permitted period so a late
    // source cannot spend several expired turns in a burst.''', '''    // Equal-nominal originals use the simulation clock's audio-steered edge.
    // Render or drawable delays can age a picture without moving later edges.''')
    replace(presentation, '''        last_original_admission_=now;
        original_epoch_.store(epoch,std::memory_order_relaxed);
''', '')
    replace(presentation, '''    void clear_original_admission() {
        if (!original_epoch_.load(std::memory_order_relaxed)) return;
        std::lock_guard lock(mutex_);
        original_epoch_.store(0,std::memory_order_relaxed);
    }
''', '')
    replace(presentation, '''    std::atomic<std::uint64_t> original_epoch_{0};
    Clock::time_point last_original_admission_{};
''', '')
    replace(presentation, '''        if (matches_original_rate(nominal,epoch) && original_epoch_.load(std::memory_order_relaxed)==epoch)
            return std::max(stamp,last_original_admission_+(nominal-nominal/100));''',
            '        if (matches_original_rate(nominal,epoch)) return stamp;')
    replace(presentation, '        original_epoch_.store(0,std::memory_order_relaxed);\n        if (resync)',
            '        if (resync)')
    window = Path('upstream/runtime/host/window.cpp')
    replace(window, '            if (!clock_originals) host_presentation::boundary.clear_original_admission();\n', '')
elif sys.argv[1] == 'docs':
    contract = Path('docs/rendering/presentation/presentation-timing.md')
    replace(contract, '''использует свой исходный дедлайн. Между допусками выдерживается не меньше
99% номинального периода, в пределах существующей коррекции таймера по
звуку. После обычного показа первый оригинал соблюдает уже назначенный
лимит. Обычный показ после оригинала ждёт полный период лимита.''',
            '''использует дедлайн игрового таймера с его коррекцией по звуку. Даже
после позднего допуска или закрытия меню каждый оригинал сохраняет свой
дедлайн. Обычный показ после оригинала ждёт полный период лимита.''')
elif sys.argv[1] == 'fixtures':
    source_turn = Path('tests/source_turn_cpu.cpp')
    source = source_turn.read_text()
    source, updates = __import__('re').subn(
        r'stamp_predecessor\((held_slot|slot|due)-(?:5|10|16)ms,16666666ns\)',
        r'stamp_predecessor(\1,16666666ns)', source)
    if updates != 10:
        raise ValueError(f'Expected ten source stamps, found {updates}')
    source_turn.write_text(source)

    clock = Path('tests/rendering/presentation/simulation_clock_cpu.cpp')
    replace(clock, '''    assert(cap.begin_original(pause,period,epoch,pause));
    assert(cap.original_deadline(pause+1ms,period,epoch)==pause+16'500'000ns);
    assert(!cap.begin_original(pause+1ms,period,epoch,pause+1ms)); // no burst after a pause
    assert(!cap.begin(pause+16'500'000ns)); // ordinary still owes the hard cap
    assert(cap.begin(pause+period));
    const auto ordinary_due=cap.deadline();
    assert(cap.original_deadline(pause+2*measured,period,epoch)==ordinary_due);
    assert(!cap.begin_original(pause+2*measured,period,epoch,ordinary_due-1ns));
    assert(cap.begin_original(pause+2*measured,period,epoch,ordinary_due));
    const auto next_stamp=ordinary_due+measured;
    assert(cap.original_deadline(next_stamp,period,epoch)==next_stamp);
    assert(cap.original_deadline(next_stamp,period,epoch+1)==cap.deadline());
    cap.clear_original_admission();
    assert(cap.original_deadline(next_stamp,period,epoch)==cap.deadline());''',
            '''    assert(cap.begin_original(pause,period,epoch,pause+12ms));
    const auto next_stamp=pause+measured;
    assert(!cap.begin(next_stamp)); // ordinary still owes the hard cap
    assert(cap.original_deadline(next_stamp,period,epoch)==next_stamp);
    assert(cap.begin_original(next_stamp,period,epoch,next_stamp));
    const auto ordinary_due=cap.deadline();
    assert(cap.begin(ordinary_due));
    const auto resumed_stamp=ordinary_due+1ms;
    assert(cap.original_deadline(resumed_stamp,period,epoch+1)==resumed_stamp);
    assert(cap.begin_original(resumed_stamp,period,epoch+1,resumed_stamp));''')
