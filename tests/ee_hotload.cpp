// Public save_state/load_state + production ELF dispatch. No game data.
#include "ps2/generated.hpp"
#include "at1_native_resources.hpp"
#include "ps2/system.hpp"
#include "ps2/state.hpp"
#include "render/renderer.hpp"
#include "render/queue.hpp"
#include "ee/hw.hpp"
#include "ee/kernel.hpp"
#include "at1_hip_scene.hpp"
#include <cstdio>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>
namespace ps2::quick {
void service();
void on_present(const renderer::DisplayPicture &);
struct ReportShot;
std::pair<unsigned, std::shared_ptr<ReportShot>> claim_requests();
bool take_picture(const std::shared_ptr<ReportShot> &, std::vector<std::uint32_t> &, std::uint32_t &, std::uint32_t &, bool);
void load() { quick_request(QuickKey::load); service(); }
bool finish();
std::vector<std::uint8_t> make_png(const std::uint32_t *, std::uint32_t, std::uint32_t);
}
namespace fixture {
extern bool fail_snapshot;
extern std::function<void(const ps2::renderer::DisplayPicture &)> delayed_report;
extern unsigned report_color, report_reads;
unsigned busy_snapshots = 0;
bool request_report_during_snapshot = false;
extern bool text_cold_boot, labels_cold_boot;
extern std::uint8_t story_id, label_id;
extern std::uint64_t next_wide_frame;
void wide_field(bool);
void wide_menu(bool shutter);
bool menu_live();
extern unsigned snapshots;
extern unsigned input_timeline_audio_resets, archive_audio_resets;
}
namespace ps2::at1_native_resources {
Session& session(){static Session s;return s;}
void Session::state(ps2::state::Stream& s,bool){
    if (s.saving()) {
        ++fixture::snapshots;
        // Exercise the retry limit without copying RAM for every attempt.
        if (fixture::busy_snapshots) {
            --fixture::busy_snapshots;
            throw ps2::kernel::CheckpointBusy{};
        }
        if (fixture::request_report_during_snapshot) {
            fixture::request_report_during_snapshot = false;
            ps2::quick_request(ps2::QuickKey::report);
            ps2::quick::on_present({77,1,1});
        }
    }
    if (s.saving() && fixture::fail_snapshot) throw std::runtime_error("fixture: cannot snapshot");
    s.tag("fixture-resource");
}
}
namespace {
int failed=0;
void check(bool ok,const char* why) { if(!ok){++failed;std::printf("FAIL %s\n",why);} }
void read_data(ps2::Cpu &c, unsigned, unsigned) {
    if (ps2::kernel::in_handler()) ps2::quick::service();
    ps2::set32(c.r[2], ps2::ld32(c.pc+508));
    c.pc=c.r[31].w[0];
}

void append_digit(ps2::Cpu &c, unsigned, unsigned) {
    const auto at = c.pc;
    const auto next = ps2::ld32(at + 4);
    ps2::set32(c.r[2], 0);
    if (next) {
        ps2::set32(c.r[3], next);
        ps2::syscall(c, c.pc);
    }
    ps2::set32(c.r[2], 10 * c.r[2].w[0] + ps2::ld32(at + 8));
    c.pc = c.r[31].w[0];
}

void check_nested_guest_calls(ps2::Cpu &c) {
    static constexpr std::uint16_t entries[4]{1};
    constexpr unsigned base0=0x1100000, first_call=0xd0;
    static constexpr ps2::UnitInfo units[]={{base0,16,append_digit,entries},{base0+16,16,append_digit,entries},
                                 {base0+32,16,append_digit,entries}};
    ps2::register_units(units, std::size(units));
    for (unsigned i = 0; i < std::size(units); ++i) {
        const auto base = units[i].base;
        ps2::st32(base + 4, i+1<std::size(units) ? first_call+i+1 : 0);
        ps2::st32(base + 8, i+1);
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
    // The first stored DEFLATE block ends inside a pixel on the second row.
    const std::vector<std::uint32_t> pixels(16000 * 2, 0x7f332211u);
    const auto png = ps2::quick::make_png(pixels.data(), 16000, 2);
    std::ofstream(std::string(argv[1]) + ".png", std::ios::binary)
        .write(reinterpret_cast<const char *>(png.data()), png.size());
    ps2::hip_scene::reset_source(true); // the synthetic fixture starts with cold, zeroed source memory
    constexpr std::uint32_t base=0x1000000;
    // A single compiled entry reads the last data word of each restored image.
    std::uint32_t a[128]{}, b[128]{};
    a[127]=1;b[127]=2;
    const std::uint16_t entries[128]={1};
    const ps2::UnitInfo unit{base,sizeof a,read_data,entries};
    ps2::register_units(&unit,1);
    auto& c=ps2::g_cpu;
    auto run=[&](){c.pc=base;c.r[31].w[0]=0x100000;ps2::dispatch(c,0,0);return c.r[2].w[0];};
    auto flush=[&](){c.r[3].w[0]=0x64;c.r[4].w[0]=2;ps2::syscall(c,0x100000);};
    std::memcpy(ps2::g_ram+base,a,sizeof a);check(run()==1,"initial native image A");
    queue_input();
    check(ps2::save_state(argv[1]),"public save A");const auto state_a=read(argv[1]);
    check(ps2::native_input_frame().down[0]==at1::input::bit(at1::input::Action::confirm),"save preserves native held input");
    std::memcpy(ps2::g_ram+base,b,sizeof b);
    check(ps2::save_state(argv[1]),"public save B");const auto state_b=read(argv[1]);
    check(run()==2,"save preserves the current data image");
    flush();check(run()==2,"cache syscall leaves image B readable");
    check(ps2::load_state(state_a.data(),state_a.size()),"public hot load A");
    check_input_reset();
    check(run()==1,"load exposes restored data A to the same entry");
    queue_input();check(ps2::load_state(state_b.data(),state_b.size()),"public hot load B");
    check_input_reset();
    check(run()==2,"reverse hot load restores data B");
    auto invalid=state_a;invalid[0]^=1;
    std::memcpy(ps2::g_ram+base,a,sizeof a);
    queue_input();check(!ps2::load_state(invalid.data(),invalid.size()),"bad magic rejected before RAM mutation");
    check(ps2::native_input_frame().down[0]==at1::input::bit(at1::input::Action::confirm),
          "early refused load preserves the current input timeline");
    ps2::reset_native_input();
    check(run()==1,"preflight rejection leaves live RAM untouched");
    std::memcpy(ps2::g_ram+base,b,sizeof b);flush();check(run()==2,"cache B before partial read");
    auto partial=state_a;partial.erase(partial.end()-12,partial.end()-8);
    queue_input();check(!ps2::load_state(partial.data(),partial.size()),"valid envelope with damaged payload fails after RAM read");
    check_input_reset();
    check(run()==1,"direct partial read reached the RAM block before failure");
    auto trailing = state_a;
    trailing.insert(trailing.end(), state_a.end() - 8, state_a.end());
    check(!ps2::load_state(trailing.data(), trailing.size()), "refuse a checkpoint with bytes after its end section");
    // F8 must use the same timeline reset as a file load and roll back a
    // late format error without retaining inputs, PCM, or source bindings.
    namespace fs = std::filesystem;
    ps2::g_options.user_data_dir = fs::path(argv[1]).parent_path().string();
    const auto states = fs::path(ps2::g_options.user_data_dir) / "states";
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
        check(notice.localized_text.empty() == (key == ps2::QuickKey::report),
              "every quick save or load result has Russian player text");
        if (!russian.empty())
            check(notice.localized_text == russian, "the notice describes the actual outcome in Russian");
    };
    // A cold-only session cannot act on either shortcut, even when no
    // checkpoint directory exists. A combined request retains F8 priority.
    constexpr auto unavailable = "F5/F8 недоступны. Используйте сохранения в игре.";
    fixture::labels_cold_boot = true;
    queue_input();
    const auto prior_snapshots = fixture::snapshots;
    for (auto key : {ps2::QuickKey::save, ps2::QuickKey::load}) {
        ps2::quick_request(key);
        ps2::quick::service();
        expect_quick(4, "cold-only shortcuts explain in-game saves", key, unavailable);
    }
    ps2::quick_request(ps2::QuickKey::save);
    ps2::quick_request(ps2::QuickKey::load);
    ps2::quick::service();
    expect_quick(4, "simultaneous cold-only requests retain F8 priority", ps2::QuickKey::load, unavailable);
    check(!fs::exists(states) && fixture::snapshots == prior_snapshots &&
          ps2::native_input_frame().down[0] == at1::input::bit(at1::input::Action::confirm),
          "cold-only shortcuts leave files, snapshots and input untouched");
    fixture::labels_cold_boot = false;
    ps2::reset_native_input();

    std::ofstream(states) << "not a directory";
    ps2::quick_request(ps2::QuickKey::save);
    ps2::quick::service();
    expect_quick(4, "F5 reports a blocked states folder", ps2::QuickKey::save,
                 "Не удалось создать папку для сохранения");
    check(fs::is_regular_file(states) && fixture::snapshots == prior_snapshots,
          "blocked F5 leaves the file and live state alone");
    fs::remove(states);
    fs::create_directory(states);
    ps2::quick_request(ps2::QuickKey::load);
    expect_quick(0, "F8 acknowledges a pending load");
    ps2::quick::service();
    expect_quick(4, "F8 without a save shows visible trouble", ps2::QuickKey::load,
                 "Нет быстрого сохранения. Нажмите F5");
    auto expect_old_state = [](std::uint32_t version, std::string_view format) {
        const auto snapshots = fixture::snapshots;
        ps2::quick::load();
        ps2::QuickNotice notice;
        const auto saved = "v" + std::to_string(version);
        const auto required = "v" + std::to_string(ps2::state::current_version);
        check(ps2::quick_notice(notice) && notice.kind == 4 && notice.key == ps2::QuickKey::load &&
              notice.text.find(std::string(format) + " " + saved) != std::string::npos &&
              notice.text.find(required) != std::string::npos && notice.text.find("memory card") != std::string::npos &&
              notice.localized_text.find(saved) != std::string_view::npos &&
              notice.localized_text.find(required) != std::string_view::npos &&
              notice.localized_text.find("с карты памяти") != std::string_view::npos,
              "F8 explains both versions and normal card recovery in both languages");
        check(fixture::snapshots == snapshots && ps2::native_input_frame().down[0],
              "unsupported state leaves rollback and pending input untouched");
    };
    invalid[0] ^= 1; // restore the magic; test the version gate, not a migrated payload
    invalid.at(8) = 66;
    write_quick(invalid);
    queue_input();
    check(!ps2::load_state(quick_file.string()), "startup load rejects v66");
    expect_old_state(66, "PS2STATE");
    // Future builds have no entry in the static table of previous versions.
    // Keep recovery instructions visible in Russian and the precise ID in the log.
    auto newer = invalid;
    const std::uint32_t future_version = UINT32_MAX;
    std::memcpy(newer.data() + 8, &future_version, sizeof future_version);
    write_quick(newer);
    ps2::quick::load();
    ps2::QuickNotice future;
    check(ps2::quick_notice(future) && future.kind == 4 && future.key == ps2::QuickKey::load &&
          future.text.find("v4294967295") != std::string::npos &&
          future.localized_text.find("с карты памяти") != std::string_view::npos,
          "future F8 keeps the exact version in the log and localized card recovery on screen");
    invalid[0] ^= 1;
    write_quick(invalid);
    ps2::quick::load();
    expect_quick(4, "wrong magic does not inherit a version diagnosis", ps2::QuickKey::load,
                 "Не удалось прочитать быстрое сохранение (F8)");
    ps2::reset_native_input();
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
    check(run() == 2, "F8 restores data B");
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

    // F5 reaches its last attempt just as F8 first encounters a busy
    // kernel. Only F5 should fail; F8 can retry on the next frame.
    const auto before_busy = fixture::snapshots;
    fixture::busy_snapshots = 60 + 1;
    ps2::QuickNotice pending;
    ps2::quick_request(ps2::QuickKey::save);
    expect_quick(0, "F5 starts retry budget", ps2::QuickKey::save);
    for (unsigned i = 0; i < 59; ++i) ps2::quick::service();
    check(!ps2::quick_notice(pending) && fixture::snapshots == before_busy + 59,
          "busy F5 retries silently for the first 59 frames");
    ps2::quick_request(ps2::QuickKey::load);
    expect_quick(0, "F8 starts its own budget");
    ps2::quick::service();
    expect_quick(4, "F5 stops on its 60th busy frame", ps2::QuickKey::save, "Не удалось сохранить игру (F5)");
    check(fixture::busy_snapshots == 0 && run() == 2, "busy F8 does not restore RAM");
    ps2::quick::service();
    expect_quick(2, "F8 succeeds on its own second frame", ps2::QuickKey::load, "Игра загружена (F8)");
    check(run() == 1, "retried F8 restored image A");
    std::memcpy(ps2::g_ram + base, b, sizeof b);

    // Block the report directory so F9 can complete its retry without
    // needing a GPU readback in the headless fixture.
    std::ofstream(states.parent_path() / "reports") << "not a directory";
    fixture::busy_snapshots = 1;
    ps2::quick_request(ps2::QuickKey::report);
    expect_quick(0, "F9 starts its own budget", ps2::QuickKey::report);
    ps2::quick::service();
    check(!ps2::quick_notice(pending) && !fixture::busy_snapshots, "busy F9 defers the report");
    ps2::quick::service();
    expect_quick(4, "retried F9 reaches the blocked report directory", ps2::QuickKey::report);

    // A live RU field can adopt a same-profile F5, not a startup
    // image or a save from a different catalog. This fixture supplies the
    // cold owners; serialization, file worker and F8 rollback are real.
    fixture::wide_field(true);
    ps2::quick_request(ps2::QuickKey::save);
    ps2::quick::service();
    expect_quick(4,"unpublished RU profile refused",ps2::QuickKey::save,"F5/F8. Текст перевода ещё не готов.");
    const auto reports=states.parent_path()/"reports";
    fs::remove(reports); // unblock F9
    fixture::story_id=3;fixture::label_id=4;
    check(!ps2::load_state(state_a.data(),state_a.size()),"cold file gate remains closed");
    check(run()==2,"refused startup image did not mutate the field");
    ps2::quick_request(ps2::QuickKey::save);
    ps2::quick::service();
    std::memcpy(ps2::g_ram+base,a,sizeof a);
    ps2::quick::load(); // drains the worker before selection
    expect_quick(2,"load same-profile field");
    check(run()==2 && fixture::next_wide_frame==ps2::frame_count()+1,"F8 restores next wide frame, not frame zero");
    check(ps2::quick_newest_state()==quick_file.string(),"native F5 does not shadow a bootable slot");
    fs::path wide_file;
    for(const auto &it:fs::recursive_directory_iterator(states))
        if(it.is_regular_file() && it.path().extension()==".state" && it.path().parent_path()!=states)
            wide_file=it.path();
    if(wide_file.empty())return 3;
    auto wide=read(wide_file.string().c_str());
    auto info_text=[](const fs::path &dir) {
        std::ifstream in(dir/"info.txt");
        return std::string(std::istreambuf_iterator<char>(in),{});
    };
    auto field_report=[] {
        ps2::quick_request(ps2::QuickKey::report);
        ps2::quick::on_present({63,1,1});
        ps2::quick::service();
    };
    fixture::story_id=0;
    const auto before_refusal=fixture::snapshots;
    field_report();
    check(fixture::snapshots==before_refusal,"F9 respects the same profile gate as F5");
    fixture::story_id=3;
    ps2::quick::load(); // drains pending reports before selecting a save
    expect_quick(2,"refused F9 leaves the original wide slot usable");
    const auto refused=fs::directory_iterator(reports)->path();
    check(!fs::exists(refused/"report.state") && fs::exists(refused/"picture.png") &&
          info_text(refused).find("text profile unavailable")!=std::string::npos,
          "refused F9 explains the missing state and keeps the picture");
    // Keep the first picture across a busy checkpoint. The next F9 arrives
    // inside serialization, before the EE collects the first report's pixels.
    fixture::busy_snapshots=1;
    field_report();
    fixture::request_report_during_snapshot=true;
    ps2::quick::service();
    fixture::story_id=0;
    ps2::quick::service();
    fixture::story_id=3;
    ps2::quick::load();
    expect_quick(2,"F9 leaves the original wide slot usable");
    fs::path accepted,second;
    for(const auto &it:fs::directory_iterator(reports)) {
        if(fs::exists(it.path()/"report.state"))accepted=it.path();
        else if(it.path()!=refused)second=it.path();
    }
    if(accepted.empty())return 4;
    const std::uint32_t first_pixel=63,second_pixel=77;
    check(!second.empty() && read((accepted/"picture.png").string().c_str())==ps2::quick::make_png(&first_pixel,1,1)
          && read((second/"picture.png").string().c_str())==ps2::quick::make_png(&second_pixel,1,1),
          "overlapping F9 requests keep their own pictures through a checkpoint retry");
    std::array<unsigned char,76> prefix{}; // magic, version and both profile identities
    std::ifstream report_state(accepted/"report.state",std::ios::binary);
    report_state.read(reinterpret_cast<char*>(prefix.data()),prefix.size());
    const auto info=info_text(accepted);
    check(report_state && wide.size()>=prefix.size() && std::equal(prefix.begin(),prefix.end(),wide.begin()) &&
          info.find("AT1WQR01")!=std::string::npos && info.find("--load-state")==std::string::npos &&
          fs::exists(accepted/"picture.png") && ps2::quick_newest_state()==quick_file.string(),
          "wide F9 uses the F5 profile and keeps the report separate from startup files");
    auto put_wide=[&] {
        std::ofstream out(wide_file,std::ios::binary);
        out.write(reinterpret_cast<const char*>(wide.data()),wide.size());
    };
    queue_input();
    const auto saved_count=fixture::snapshots;
    fixture::label_id=5;
    ps2::quick::load();
    expect_quick(4,"different catalogs have independent slots");
    fixture::label_id=4;
    const auto saved_version = wide.at(8);
    wide.at(8)=70;put_wide();
    expect_old_state(70, "AT1WQR01");
    wide.at(8)=saved_version;
    wide.at(12)^=1;put_wide();
    ps2::quick::load();
    expect_quick(4,"a misplaced file still fails the full profile check",ps2::QuickKey::load,
                 "Не удалось прочитать быстрое сохранение (F8)");
    check(fixture::snapshots==saved_count && ps2::native_input_frame().down[0],
          "no rollback capture or input retirement on profile mismatch");
    wide.at(12)^=1;
    wide.at(wide.size()-16)^=1;put_wide();
    std::memcpy(ps2::g_ram+base,a,sizeof a);
    ps2::quick::load();
    expect_quick(4,"late RU payload error rolls back a wide load");
    check(!ps2::halted() && run()==1,"wide rollback preserved original RAM");
    check_input_reset();
    fixture::wide_menu(true);
    const auto shutter_snapshots=fixture::snapshots;
    ps2::quick::load();
    expect_quick(4,"transition has no rollback owner",ps2::QuickKey::load,"F5/F8 недоступны в этой сцене.");
    check(fixture::snapshots==shutter_snapshots,"shutters attempted a checkpoint");

    fixture::wide_menu(false);
    ps2::quick::load();
    expect_quick(4,"bad field payload rolls back to Tab");
    check(!ps2::halted() && run()==1 && fixture::menu_live(),"Tab lost after late failure");
    wide.at(wide.size()-16)^=1;put_wide();
    ps2::quick::load();
    expect_quick(2,"load an existing field from Tab");
    check(run()==2 && !fixture::menu_live(),"Tab survived field load");
    fixture::wide_menu(false);
    ps2::quick_request(ps2::QuickKey::save);
    ps2::quick::service();
    fixture::wide_field(true);
    std::memcpy(ps2::g_ram+base,a,sizeof a);
    ps2::quick::load();
    expect_quick(2,"load Tab from the field");
    check(run()==2 && fixture::menu_live(),"menu payload was not restored");
    check(ps2::quick_newest_state()==quick_file.string(),"menu F5 shadowed the bootable slot");
    fixture::wide_field(false);
    check(!ps2::load_state(wide.data(),wide.size()),"wide image is never a bootable raw state");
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
    check(run()==2,"warm ELF load replaces data without changing native code");
    // EI dispatch must restore the interrupted CPU context.
    c.cop0[12]=1;
    c.r[3].w[0]=0x12;c.r[4].w[0]=1;c.r[5].w[0]=base;
    c.r[6].w[0]=0;c.r[7].w[0]=0;ps2::syscall(c,0x100000);
    ps2::hw::dmac_set_mask(1,true);ps2::hw::dmac_raise(1);
    c.pc=0x120004;c.r[2].d[0]=0x12345678;
    ps2::quick_request(ps2::QuickKey::save);
    expect_quick(0, "F5 acknowledges a pending save", ps2::QuickKey::save);
    const auto before_ei = fixture::snapshots;
    ps2::set_interrupts(c,true);
    check(fixture::snapshots == before_ei + 1 && !ps2::quick_notice(pending),
          "the real EE handler defers F5 until a safe frame");
    check(!ps2::hw::dmac_pending(),"EI dispatches the registered native handler");
    check(c.pc==0x120004 && c.r[2].d[0]==0x12345678,
          "nested native handler restores interrupted caller state");
    // A backup folder can have the name of its source state. It is
    // neither an F8 candidate nor a slot in the 20-save retention limit.
    const auto backup = states / "quick_backup.state";
    fs::create_directory(backup);
    fs::last_write_time(backup, fs::last_write_time(quick_file) + std::chrono::hours(1));
    check(ps2::quick_newest_state() == quick_file.string(), "ignore folders in quick-load selection");
    const auto older = fs::last_write_time(quick_file) - std::chrono::hours(1);
    for (int i = 0; i < 18; ++i) {
        const auto extra = states / ("quick_extra_" + std::to_string(i) + ".state");
        std::ofstream(extra) << "placeholder";
        fs::last_write_time(extra, older);
    }
    fs::last_write_time(quick_file, older - std::chrono::hours(1));
    const auto expired = states / "quick_expired.state";
    std::ofstream(expired) << "old";
    fs::last_write_time(expired, fs::last_write_time(quick_file) - std::chrono::hours(1));
    const auto temp_file = states / "quick_failed.state.tmp";
    std::ofstream(temp_file) << "partial";
    const auto temp_folder = states / "quick_backup.state.tmp";
    fs::create_directory(temp_folder);
    ps2::quick::service(); // Retry the F5 deferred by the EI handler.
    ps2::quick::finish(); // Wait for the real file worker's completion.
    expect_quick(1, "F5 confirms a completed save", ps2::QuickKey::save, "Игра сохранена (F5)");
    const fs::path newest = ps2::quick_newest_state();
    check(fs::is_regular_file(newest) && newest != quick_file && fs::last_write_time(newest) > older,
          "F8 selects the new F5 file ahead of placeholders and a newer directory");
    check(fs::is_regular_file(quick_file), "F5 keeps the 20th file despite a backup folder");
    check(fs::is_directory(temp_folder), "F5 cleanup leaves folders alone");
    check(!fs::exists(expired) && !fs::exists(temp_file), "F5 still prunes expired and partial files");
    ps2::quick_request(ps2::QuickKey::report);
    expect_quick(0, "F9 progress remains out of the picture", ps2::QuickKey::report);
    check_nested_guest_calls(c);

    const auto previous_reads=fixture::report_reads;
    ps2::renderer::queue::render().start();
    std::vector<std::uint32_t> report_pixels;
    unsigned w{}, h{};
    const auto take_picture=[&](bool emergency) {
        return ps2::quick::take_picture(ps2::quick::claim_requests().second,report_pixels,w,h,emergency);
    };
    // A completely stalled owner cannot prevent a text-only report. Its
    // pending read must not consume GPU work or fulfill a later request.
    check(!take_picture(false) && bool(fixture::delayed_report),
          "F9 bounded wait without a new source");
    ps2::quick_request(ps2::QuickKey::report);
    if (fixture::delayed_report) fixture::delayed_report({77,1,1});
    check(fixture::report_reads==previous_reads,"retired F9 does not read a stale picture");
    fixture::report_color=42;
    check(take_picture(false) && w==1 && h==1 && report_pixels==std::vector<unsigned>{42},
          "F9 takes the current picture without another EE tick");
    ps2::quick_request(ps2::QuickKey::report);
    ps2::quick::on_present({63,1,1});
    check(take_picture(true) && report_pixels==std::vector<unsigned>{63},
          "watchdog can use the completed graphics-owner read");
    ps2::quick_request(ps2::QuickKey::report);
    check(!take_picture(true) && fixture::report_reads==previous_reads+2,
          "watchdog never enters the GPU from the window thread");
    std::remove(argv[1]);std::printf("hot-load: %d failed\n",failed);return failed?1:0;
}
