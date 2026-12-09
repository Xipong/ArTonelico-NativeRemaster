// Public save_state/load_state + production native-module dispatch. No game data.
#include "ps2/generated.hpp"
#include "at1_native_resources.hpp"
#include "ps2/system.hpp"
#include "hw.hpp"
#include "at1_hip_scene.hpp"
#include <cstdio>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>
namespace ps2::quick { void save(); void load(); void finish(); }
namespace fixture {
extern bool fail_snapshot;
extern bool text_cold_boot;
extern unsigned snapshots;
extern unsigned input_timeline_audio_resets, archive_audio_resets;
}
namespace ps2::at1_native_resources {
Session& session(){static Session s;return s;}
void Session::state(ps2::state::Stream& s,bool){
    if(s.saving())++fixture::snapshots;
    if (s.saving() && fixture::fail_snapshot) throw std::runtime_error("fixture: cannot snapshot");
    s.tag("fixture-resource");
}
}
namespace {
int failed=0;
void check(bool ok,const char* why) { if(!ok){++failed;std::printf("FAIL %s\n",why);} }
void before(ps2::Cpu& c,std::uint32_t,std::uint32_t){ps2::set32(c.r[2],1);c.pc=c.r[31].w[0];}
void after(ps2::Cpu& c,std::uint32_t,std::uint32_t){ps2::set32(c.r[2],2);c.pc=c.r[31].w[0];}
// Each guest module calls the next syscall and appends its own data digit
// after returning. Reading with a callee's relocation base changes the result.
void append_module_digit(ps2::Cpu &c, unsigned, unsigned) {
    const auto next = ps2::ld32(c.base + 4);
    ps2::set32(c.r[2], 0);
    if (next) {
        ps2::set32(c.r[3], next);
        ps2::syscall(c, c.pc);
    }
    ps2::set32(c.r[2], 10 * c.r[2].w[0] + ps2::ld32(c.base + 8));
    c.pc = c.r[31].w[0];
}

void check_nested_guest_calls(ps2::Cpu &c) {
    static constexpr std::uint16_t entries[]{1};
    static constexpr ps2::UnitInfo unit{0, 4, append_module_digit, entries};
    static constexpr std::array modules{
        ps2::ModuleInfo{"A", 0x1100000, 4, nullptr, 0, &unit, 1},
        ps2::ModuleInfo{"B", 0x1101000, 4, nullptr, 0, &unit, 1},
        ps2::ModuleInfo{"C", 0x1102000, 4, nullptr, 0, &unit, 1},
    };
    ps2::register_modules(modules.data(), modules.size());
    constexpr unsigned first_call = 0xd0;
    for (unsigned i = 0; i < modules.size(); ++i) {
        const auto base = modules[i].fixed_base;
        ps2::st32(base + 4, i + 1 < modules.size() ? first_call + i + 1 : 0);
        ps2::st32(base + 8, i + 1);
        ps2::set32(c.r[3], 0x74);  // SetSyscall
        ps2::set32(c.r[4], first_call + i);
        ps2::set32(c.r[5], base);
        ps2::syscall(c, c.pc);
    }
    ps2::set32(c.r[3], first_call);
    ps2::syscall(c, c.pc);
    check(c.r[2].w[0] == 321, "C, B and A read their own guest data after nested returns");
}

std::vector<std::uint8_t> read(const char* p) {std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
void queue_input() {
    using namespace at1::input;
    ps2::submit_native_input({Action::confirm,Edge::press,Source::desktop});
    ps2::latch_pads_now();
    check(ps2::native_input_frame().down[0]==bit(Action::confirm),"native input published before timeline replacement");
    ps2::submit_native_input({Action::cancel,Edge::press,Source::controller});
    ps2::submit_native_input({Action::cancel,Edge::release,Source::controller});
}
void check_input_reset() {
    const auto cleared=ps2::native_input_frame();
    check(cleared.count==0 && !cleared.down[0] && !cleared.pressed[0],"load clears previously published native edges immediately");
    ps2::latch_pads_now();
    check(!ps2::native_input_frame().buttons(0),"load retires pending native tap and held button");
}
}
int main(int argc,char** argv) {
    if(argc!=2)return 2;
    ps2::hip_scene::reset_source(true); // the synthetic fixture starts with cold, zeroed source memory
    constexpr std::uint32_t base=0x1000000;
    // 126 NOPs then jr ra / addiu v0: only the last (delay-slot) word differs.
    // Spot checks of unchanged early words must not be mistaken for a rematch.
    std::uint32_t a[128]{},b[128]{},ca[256]{},cb[256]{};
    a[126]=b[126]=0x03e00008;a[127]=0x24020001;b[127]=0x24020002;
    for(unsigned i=0;i<128;++i){ca[2*i]=cb[2*i]=4*i;ca[2*i+1]=a[i];cb[2*i+1]=b[i];}
    const std::uint16_t entries[128]={1};
    const ps2::UnitInfo units[]={{0,sizeof a,before,entries},{0,sizeof b,after,entries}};
    const ps2::ModuleInfo modules[]={{"before",base,sizeof a,ca,128,&units[0],1},{"after",base,sizeof b,cb,128,&units[1],1}};
    const ps2::UnitInfo empty{};ps2::register_units(&empty,0);ps2::register_modules(modules,2);
    auto& c=ps2::g_cpu;
    auto run=[&](){c.pc=base;c.r[31].w[0]=0x100000;ps2::dispatch(c,0,0);return c.r[2].w[0];};
    auto flush=[&](){c.r[3].w[0]=0x64;c.r[4].w[0]=2;ps2::syscall(c,0x100000);};
    std::memcpy(ps2::g_ram+base,a,sizeof a);check(run()==1,"initial native image A");
    queue_input();
    check(ps2::save_state(argv[1]),"public save A");const auto state_a=read(argv[1]);
    check(ps2::native_input_frame().down[0]==at1::input::bit(at1::input::Action::confirm),"save preserves native held input");
    std::memcpy(ps2::g_ram+base,b,sizeof b);
    check(ps2::save_state(argv[1]),"public save B");const auto state_b=read(argv[1]);
    check(run()==1,"save does not invalidate cached execution");
    flush();check(run()==2,"future execution cached native image B");
    check(ps2::load_state(state_a.data(),state_a.size()),"public hot load A");
    check_input_reset();
    check(run()==1,"load rematches A despite identical entry word");
    queue_input();check(ps2::load_state(state_b.data(),state_b.size()),"public hot load B");
    check_input_reset();
    check(run()==2,"reverse hot load rematches B without recompilation");
    auto invalid=state_a;invalid[0]^=1;
    std::memcpy(ps2::g_ram+base,a,sizeof a);
    queue_input();check(!ps2::load_state(invalid.data(),invalid.size()),"bad magic rejected before RAM mutation");
    check(ps2::native_input_frame().down[0]==at1::input::bit(at1::input::Action::confirm),
          "early refused load preserves the current input timeline");
    ps2::reset_native_input();
    check(run()==2,"preflight rejection leaves cached image untouched");
    std::memcpy(ps2::g_ram+base,b,sizeof b);flush();check(run()==2,"cache B before partial read");
    auto partial=state_a;partial.erase(partial.end()-12,partial.end()-8);
    queue_input();check(!ps2::load_state(partial.data(),partial.size()),"valid envelope with damaged payload fails after RAM read");
    check_input_reset();
    check(run()==1,"partial-read failure cannot retain future-image cache");
    auto trailing = state_a;
    trailing.insert(trailing.end(), state_a.end() - 8, state_a.end());
    check(!ps2::load_state(trailing.data(), trailing.size()), "refuse a checkpoint with bytes after its end section");
    // F8 must use the same timeline reset as a file load and roll back a
    // late format error without retaining inputs, PCM, or source bindings.
    namespace fs = std::filesystem;
    ps2::g_options.user_data_dir = fs::path(argv[1]).parent_path().string();
    const auto states = fs::path(ps2::g_options.user_data_dir) / "states";
    fs::create_directory(states);
    const auto quick_file = states / "quick_fixture.state";
    auto write_quick = [&] (const std::vector<std::uint8_t>& bytes) {
        std::ofstream out(quick_file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        out.close();
        check(bool(out), "write isolated F8 fixture");
    };
    auto expect_quick = [] (int kind, const char* message, ps2::QuickKey key = ps2::QuickKey::load,
                            std::string_view russian = {}) {
        ps2::QuickNotice notice;
        check(ps2::quick_notice(notice) && notice.kind == kind && notice.key == key, message);
        check(notice.show_on_picture() == (kind != 0 && key != ps2::QuickKey::report),
              "only final F5/F8 answers belong over the game picture");
        check(notice.russian_text.empty() == (key == ps2::QuickKey::report),
              "every quick save or load result has Russian player text");
        if (!russian.empty())
            check(notice.russian_text == russian, "the notice describes the actual outcome in Russian");
    };
    ps2::quick_request(ps2::QuickKey::load);
    expect_quick(0, "F8 acknowledges a pending load");
    ps2::quick::load();
    expect_quick(4, "F8 without a save shows visible trouble", ps2::QuickKey::load,
                 "Нет быстрого сохранения. Нажмите F5");
    // Public F8 admission precedes even the rollback snapshot. Neither a
    // cold-only feature nor a bad package prefix may disturb the live image.
    for(bool guarded:{false,true}) {
        auto early=state_a;if(!guarded)early[12]^=1;
        write_quick(early);queue_input();
        const auto snapshots=fixture::snapshots;
        const auto audio=fixture::input_timeline_audio_resets;
        const auto archive=fixture::archive_audio_resets;
        fixture::text_cold_boot=guarded;
        ps2::quick::load();
        fixture::text_cold_boot=false;
        expect_quick(4,"F8 reports admission refusal");
        check(fixture::snapshots==snapshots&&fixture::input_timeline_audio_resets==audio&&
              fixture::archive_audio_resets==archive&&
              ps2::native_input_frame().down[0]==at1::input::bit(at1::input::Action::confirm),
              "refused F8 leaves backup, input and host owners untouched");
        ps2::reset_native_input();
    }
    write_quick(state_b);
    queue_input();
    auto audio_resets = fixture::input_timeline_audio_resets;
    auto archive_audio_resets = fixture::archive_audio_resets;
    ps2::quick::load();
    expect_quick(2, "F8 reports successful load", ps2::QuickKey::load, "Игра загружена (F8)");
    check_input_reset();
    check(run() == 2, "F8 restores executable image B");
    check(fixture::input_timeline_audio_resets == audio_resets + 1 &&
          fixture::archive_audio_resets == archive_audio_resets + 1,
          "F8 retires queued host PCM and archive audio sources");

    // Keep the magic, version and end marker and damage a section after RAM.
    auto bad_quick = state_a;
    bad_quick.erase(bad_quick.end() - 12, bad_quick.end() - 8);
    write_quick(bad_quick);
    queue_input();
    audio_resets = fixture::input_timeline_audio_resets;
    archive_audio_resets = fixture::archive_audio_resets;
    ps2::quick::load();
    expect_quick(4, "F8 reports late load failure after restoring live state");
    check_input_reset();
    check(!ps2::halted() && run() == 2, "F8 rollback restores image B and keeps running");
    check(fixture::input_timeline_audio_resets == audio_resets + 2 &&
          fixture::archive_audio_resets == archive_audio_resets + 2,
          "F8 retires queued PCM and archive audio sources before failed load and rollback");

    write_quick(state_a);
    queue_input();
    audio_resets = fixture::input_timeline_audio_resets;
    archive_audio_resets = fixture::archive_audio_resets;
    fixture::fail_snapshot = true;
    ps2::quick::load();
    fixture::fail_snapshot = false;
    expect_quick(4, "F8 reports snapshot failure without trying the load");
    check(!ps2::halted() && run() == 2, "F8 leaves image B running without a rollback snapshot");
    check(fixture::input_timeline_audio_resets == audio_resets &&
          fixture::archive_audio_resets == archive_audio_resets &&
          ps2::native_input_frame().down[0] == at1::input::bit(at1::input::Action::confirm),
          "F8 leaves live audio/input intact when no load starts");
    ps2::reset_native_input();
    // A supported warm ELF load replaces instructions without guest FlushCache.
    std::vector<std::uint8_t> elf(84+sizeof b);
    std::memcpy(elf.data(),"\177ELF\1\1\1",7);
    auto put=[&](unsigned at,unsigned value){std::memcpy(elf.data()+at,&value,4);};
    put(24,base);put(28,52);put(40,32u<<16);put(44,1);
    put(52,1);put(56,84);put(60,base);put(68,sizeof b);put(72,sizeof b);
    std::memcpy(elf.data()+84,b,sizeof b);
    std::uint32_t entry=0;
    struct DelayedPixels final : ps2::DeviceRamBytes {
        bool ready{};
        bool readable() const override {return ready;}
        void copy(std::size_t extent,std::size_t offset,std::span<std::uint8_t> out) const override {
            if(!ready || extent!=4)throw std::runtime_error("ELF overlay joined unrelated captured bytes");
            for(auto &byte:out)byte=static_cast<std::uint8_t>(0x40+offset++);
        }
    };
    const auto delayed=std::make_shared<DelayedPixels>();
    const auto boundary=base+sizeof b;
    ps2::publish_device_ram(boundary-2,4,delayed);
    queue_input();check(ps2::load_elf(elf,entry) && entry==base,"public warm ELF load B");
    check_input_reset();
    check(ps2::deferred_ram::pending.load(),"surviving capture remains device-owned after ELF load");
    delayed->ready=true;
    check(ps2::ld16(boundary)==0x4342,"partial ELF overlay kept original capture offsets");
    check(run()==2,"warm ELF load rematches new native image B");
    // EI dispatches a registered native module handler while another module
    // is interrupted; its host relocation base must survive the public route.
    c.cop0[12]=1;
    c.r[3].w[0]=0x12;c.r[4].w[0]=1;c.r[5].w[0]=base;
    c.r[6].w[0]=0;c.r[7].w[0]=0;ps2::syscall(c,0x100000);
    ps2::hw::dmac_set_mask(1,true);ps2::hw::dmac_raise(1);
    c.pc=0x120004;c.base=0x1800000;c.r[2].d[0]=0x12345678;
    ps2::set_interrupts(c,true);
    check(!ps2::hw::dmac_pending(),"EI dispatches the registered native handler");
    check(c.base==0x1800000 && c.pc==0x120004 && c.r[2].d[0]==0x12345678,
          "nested native handler restores interrupted module base and caller state");
    ps2::quick_request(ps2::QuickKey::save);
    expect_quick(0, "F5 acknowledges a pending save", ps2::QuickKey::save);
    ps2::quick::save();
    ps2::quick::finish(); // Wait for the real file worker's completion.
    expect_quick(1, "F5 confirms a completed save", ps2::QuickKey::save, "Игра сохранена (F5)");
    ps2::quick_request(ps2::QuickKey::report);
    expect_quick(0, "F9 progress remains out of the picture", ps2::QuickKey::report);
    check_nested_guest_calls(c);
    std::remove(argv[1]);std::printf("hot-load cache: %d failed\n",failed);return failed?1:0;
}
