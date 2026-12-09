#include <map>
#include <utility>
#include "at1_backdrop_layout.hpp"
#include "at1_guest_source_ram.hpp"
#include "scene_registry_revision.hpp"
#include "at1_hud_source.hpp"
#include "at1_field_camera.hpp"
#include "at1_qmap_atlas.hpp"
#include "at1_widescreen.hpp"
#include "at1_ui_screen.hpp"

void equipment_hook_002D5658(ps2::Cpu&);void equipment_hook_002D56AC(ps2::Cpu&);
void reyv_stage4_initialize(ps2::Cpu&,std::uint32_t,std::uint32_t);void reyv_stage4_update(ps2::Cpu&,std::uint32_t,std::uint32_t);void reyv_child_resume(ps2::Cpu&,std::uint32_t,std::uint32_t);extern bool reyv_hold_stage4;
void equipment_hook_002D5044(ps2::Cpu&);
extern bool reyv_assert_child_suspended;
void reyv_child_initialize(ps2::Cpu&,std::uint32_t,std::uint32_t);void reyv_child_update(ps2::Cpu&,std::uint32_t,std::uint32_t);
extern unsigned reyv_next_stage,reyv_details,reyv_song_calls,reyv_song_actor;
void reyv_popup_draw(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002D5984(ps2::Cpu&);
void equipment_hook_002D5A60(ps2::Cpu&);
void equipment_hook_002D5A74(ps2::Cpu&);
void equipment_hook_002D4928(ps2::Cpu&);
void equipment_hook_002D4B60(ps2::Cpu&);
extern bool reyv_capture;extern unsigned reyv_available,reyv_child_calls;
void reyv_initialize(ps2::Cpu&,std::uint32_t,std::uint32_t);void reyv_update(ps2::Cpu&,std::uint32_t,std::uint32_t);void reyv_draw(ps2::Cpu&,std::uint32_t,std::uint32_t);
void popup_size(ps2::Cpu&,unsigned,unsigned);
void equipment_hook_002D685C(ps2::Cpu&);
void equipment_hook_002D68C0(ps2::Cpu&);
void equipment_hook_002D68D4(ps2::Cpu&);
void equipment_hook_002D663C(ps2::Cpu&);
void equipment_hook_002D66A0(ps2::Cpu&);
extern bool grath_capture;extern unsigned grath_draw_calls;
void grath_category_activate(ps2::Cpu&,unsigned,unsigned);void grath_update(ps2::Cpu&,unsigned,unsigned);void grath_draw(ps2::Cpu&,unsigned,unsigned);
extern bool gallery_capture,gallery_skip_image;extern unsigned gallery_image_packets;extern std::vector<int> gallery_resources;
void gallery_map_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void gallery_update_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void gallery_draw_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002D75F4(ps2::Cpu&);
void equipment_hook_002D7658(ps2::Cpu&);
void equipment_hook_002D7674(ps2::Cpu&);
void equipment_hook_002D7414(ps2::Cpu&);
void equipment_hook_002D7340(ps2::Cpu&);
void equipment_hook_002D73CC(ps2::Cpu&);
void equipment_hook_002D73D0(ps2::Cpu&);
void equipment_hook_001345E8(ps2::Cpu&);
void equipment_hook_001348A4(ps2::Cpu&);
void movie_owned_update(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002D7034(ps2::Cpu&);
void equipment_hook_002D7098(ps2::Cpu&);
void equipment_hook_002D70AC(ps2::Cpu&);
void equipment_hook_002D6F00(ps2::Cpu&);
void equipment_hook_002D6D64(ps2::Cpu&);
void equipment_hook_002D6DB0(ps2::Cpu&);
void equipment_hook_002D6F30(ps2::Cpu&);
void equipment_hook_002D7018(ps2::Cpu&);
void movie_theater_map(ps2::Cpu&,std::uint32_t,std::uint32_t);
void movie_theater_update(ps2::Cpu&,std::uint32_t,std::uint32_t);
void music_constructor(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002D6BDC(ps2::Cpu&);
void equipment_hook_002D6C40(ps2::Cpu&);
void equipment_hook_002D6C54(ps2::Cpu&);
void equipment_hook_002D6B44(ps2::Cpu&);
void equipment_hook_002D699C(ps2::Cpu&);
void equipment_hook_002D69F0(ps2::Cpu&);
void music_list_initialize(ps2::Cpu&,std::uint32_t,std::uint32_t);
void music_selector_activate(ps2::Cpu&,std::uint32_t,std::uint32_t);
void music_hall_map(ps2::Cpu&,std::uint32_t,std::uint32_t);
void music_hall_update(ps2::Cpu&,std::uint32_t,std::uint32_t);
extern int music_command;
extern std::vector<std::pair<unsigned,int>> movie_calls;
extern bool movie_capture;
extern void(*movie_playback_probe)();
unsigned movie_playback_checks=0;
void equipment_hook_002D438C(ps2::Cpu&);
void equipment_hook_002D43E8(ps2::Cpu&);
void equipment_hook_002D43FC(ps2::Cpu&);
void equipment_hook_002D42B4(ps2::Cpu&);
void equipment_hook_002D4378(ps2::Cpu&);
void equipment_hook_002D4168(ps2::Cpu&);
void equipment_hook_002D41B4(ps2::Cpu&);
void extra_initialize(ps2::Cpu&,std::uint32_t,std::uint32_t);
void extra_selector_call(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002D3DB0(ps2::Cpu&);
void equipment_hook_002D3E54(ps2::Cpu&);
void equipment_hook_002D3E60(ps2::Cpu&);
void equipment_hook_002D3C18(ps2::Cpu&);
void equipment_hook_002D3D9C(ps2::Cpu&);
void equipment_hook_002D3504(ps2::Cpu&);
void equipment_hook_002D358C(ps2::Cpu&);
void title_stage_initialize(ps2::Cpu&,std::uint32_t,std::uint32_t);
void title_choices_initialize(ps2::Cpu&,std::uint32_t,std::uint32_t);
void title_selector_call(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_00312400(ps2::Cpu&);
void equipment_hook_0031246C(ps2::Cpu&);
void equipment_hook_00312480(ps2::Cpu&);
void equipment_hook_00310A8C(ps2::Cpu&);
void equipment_hook_00310BB0(ps2::Cpu&);
void shop_root_widget(ps2::Cpu&,std::uint32_t,std::uint32_t);
void install_confirmation_call(ps2::Cpu&,std::uint32_t,std::uint32_t);
void install_recipe_list(ps2::Cpu&,std::uint32_t,std::uint32_t);
void install_slot_selector(ps2::Cpu&,std::uint32_t,std::uint32_t);
void install_number_selector(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002CD268(ps2::Cpu&);
void equipment_hook_002CD280(ps2::Cpu&);
void equipment_hook_002CD2FC(ps2::Cpu&);
void equipment_hook_002CD308(ps2::Cpu&);
void equipment_hook_002CCC08(ps2::Cpu&);
void equipment_hook_002CCDFC(ps2::Cpu&);
void help_root_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void help_child_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002CADA8(ps2::Cpu&);
void equipment_hook_002CAD84(ps2::Cpu&);
void equipment_hook_002CADC0(ps2::Cpu&);
void equipment_hook_002CA7EC(ps2::Cpu&);
void equipment_hook_002CA870(ps2::Cpu&);
void song_tabs_selector(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002C8AA0(ps2::Cpu&);
void equipment_hook_002C8B00(ps2::Cpu&);
void equipment_hook_002C8B74(ps2::Cpu&);
void equipment_hook_002C82D8(ps2::Cpu&);
void equipment_hook_002C8380(ps2::Cpu&);
void formation_root_selector(ps2::Cpu&,std::uint32_t,std::uint32_t);
void formation_party_selector(ps2::Cpu&,std::uint32_t,std::uint32_t);
void formation_support_selector(ps2::Cpu&,std::uint32_t,std::uint32_t);
void formation_list_selector(ps2::Cpu&,std::uint32_t,std::uint32_t);
void cards_child_1(ps2::Cpu&,std::uint32_t,std::uint32_t);
void cards_child_2(ps2::Cpu&,std::uint32_t,std::uint32_t);
void cards_child_3(ps2::Cpu&,std::uint32_t,std::uint32_t);
void cards_child_4(ps2::Cpu&,std::uint32_t,std::uint32_t);
void indexed_root_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002C6C6C(ps2::Cpu&);
void equipment_hook_002C6CBC(ps2::Cpu&);
void equipment_hook_002C6D48(ps2::Cpu&);
void equipment_hook_002C6500(ps2::Cpu&);
void equipment_hook_002C65AC(ps2::Cpu&);
void shop_buy_confirmation(ps2::Cpu&,std::uint32_t,std::uint32_t);
void shop_sell_confirmation(ps2::Cpu&,std::uint32_t,std::uint32_t);
void shop_root_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void shop_buy_quantity(ps2::Cpu&,std::uint32_t,std::uint32_t);
void shop_sell_quantity(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002DD488(ps2::Cpu&);
void equipment_hook_002DD4F8(ps2::Cpu&);
void equipment_hook_002DD6C0(ps2::Cpu&);
void equipment_hook_002DBBA8(ps2::Cpu&);
void equipment_hook_002DBD68(ps2::Cpu&);
void shop_buy_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void shop_sell_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_0030C4E8(ps2::Cpu&);
void equipment_hook_0030C3E0(ps2::Cpu&);
void equipment_hook_0030C4D4(ps2::Cpu&);
void equipment_hook_0030C0F0(ps2::Cpu&);
void equipment_hook_0030C314(ps2::Cpu&);
void equipment_hook_0030C334(ps2::Cpu&);
void equipment_hook_0030C34C(ps2::Cpu&);
void equipment_hook_0030C578(ps2::Cpu&);
void popup_initialize(ps2::Cpu&,std::uint32_t,std::uint32_t);
void popup_activate(ps2::Cpu&,std::uint32_t,std::uint32_t);
void save_overwrite_popup(ps2::Cpu&,std::uint32_t,std::uint32_t);
void save_slots_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_002C3D34(ps2::Cpu&);
void equipment_hook_002C3D98(ps2::Cpu&);
void equipment_hook_002C3E24(ps2::Cpu&);
void equipment_hook_002C2784(ps2::Cpu&);
void equipment_hook_002C2A5C(ps2::Cpu&);
void status_tabs_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
void equipment_hook_00310588(ps2::Cpu&);
void equipment_hook_003105EC(ps2::Cpu&);
void equipment_hook_00310604(ps2::Cpu&);
void equipment_hook_0013CC38(ps2::Cpu&);
void equipment_hook_0013CD68(ps2::Cpu&);
void equipment_hook_0030DAFC(ps2::Cpu&);
void equipment_hook_0030DC90(ps2::Cpu&);
void equipment_selector_native(ps2::Cpu&,std::uint32_t,std::uint32_t);
// Included after the existing source-certified fixture initializers by Python.
// No game dispatch is replaced with a successful return in these assertions.
namespace ps2 {
std::uint64_t test_frame=10;
std::uint64_t test_run=10;
std::uint64_t frame_count(){return test_frame;}
std::uint64_t now(){return test_frame*(kEeClock/60);}
std::uint64_t frames_run(){return test_run;}
}
void hook_002BF4EC(ps2::Cpu&);void hook_002BF064(ps2::Cpu&);void hook_002BF544(ps2::Cpu&);
void hook_002BF5B0(ps2::Cpu&);void hook_002BF5DC(ps2::Cpu&);void hook_002BF6AC(ps2::Cpu&);void hook_002BF6CC(ps2::Cpu&);
void hook_0018BDD0(ps2::Cpu&);void hook_00195D74(ps2::Cpu&);void common_draw(ps2::Cpu&);
void native_confirm(ps2::Cpu&,std::uint32_t,std::uint32_t);
void native_main_cancel(ps2::Cpu&,std::uint32_t,std::uint32_t);extern int main_cleanup_count;
void native_main_result(ps2::Cpu&,std::uint32_t,std::uint32_t);extern int native_dispatch_id;
using ps2::at1_desktop_pointer::Owner;
auto &co=ps2::at1_desktop_pointer::session();
void clock_at(unsigned f){ps2::test_frame=ps2::test_run=f;}
namespace fixture_geometry=::at1::presented_geometry;
desktop_input::GeometryReceipt fixture_visible_geometry;
std::map<std::uint64_t,std::shared_ptr<const fixture_geometry::Source>> fixture_sources;
void seal_fixture_roster(unsigned frame) {
 if(auto source=::at1::hud_source::seal_roster(frame).pointer)
     fixture_sources[frame]=std::move(source);
}
void submit(unsigned f){
 // The extracted original draws stop at the controlled renderer endpoint.
 // Their source bounds/actions are still collected by the real Coordinator;
 // The field menu has one body per row, other menus use one completion marker.
 if(fixture_geometry::active && fixture_geometry::active.identity.source==f && !fixture_geometry::parts) {
     const auto parts=fixture_geometry::active.identity.owner==unsigned(Owner::main_menu) ? ps2::ld32(mf::N+12) : 1u;
     for(unsigned i=0;i<parts;++i)check(fixture_geometry::issue()==i,"controlled renderer completion marker");
 }
 clock_at(f);co.on_frame_submitted(ram,f);seal_fixture_roster(f);
}
desktop_input::GeometryReceipt rendered_geometry(unsigned scanout,::at1::dialogue_scene::Receipt side={}) {
 seal_fixture_roster(scanout);
 const auto entry=fixture_sources.find(side.source?side.source:scanout);
 if(entry==fixture_sources.end())return {};
 const auto &source=entry->second;
 if(!source || !source->actions || !source->parts)return {};
 fixture_geometry::Roster roster;
 const auto &ticket=source->ticket;
 for(unsigned i=0;i<source->parts;++i)roster.accept(ticket.identity.source,ticket.identity.serial,ticket.packet_epoch,i);
 if(!roster.complete(*source))return {};
 auto scale=transport.environment().widescreen ? ::at1::camera::active_x_scale() : ::at1::camera::classic_x_scale;
 if(source->dialogue_serial || side) {
     if(!side.shown_at(scanout) || side.serial!=source->dialogue_serial || side.slot!=source->dialogue_slot)return {};
     scale=side.x_scale;
 }
 return fixture_geometry::project(source,side?side.generation:1000+scanout,scale,side?side.dx:0);
}
bool ack(unsigned f,bool success=true){
 const auto geometry=rendered_geometry(f);
 bool r=false;std::thread render([&]{
     if(success){transport.shown_scene(0,f,{},geometry);fixture_visible_geometry=geometry;}
     r=co.on_frame_presented(f,success,true,0,geometry);
 });render.join();return r;
}
void flush(){co.frame_boundary(ram);}
void draw_dialogue(){ps2::Cpu c{};c.budget=1000000;c.r[17].w[0]=SLOT+16;c.r[29].w[0]=SP;c.r[13].w[0]=0x58efe0;c.r[12].w[0]=20;native_draw(c,0,0);}
void dclick(int x=110,int y=220){auto r=transport.click(ps2::test_frame,(x*65536+639)/640,(y*65536+447)/448,false);check(r.buttons==0,"global confirm leaked");}
void start_menu(ps2::Cpu &c,unsigned n=mf::N,unsigned mode=1){
 c.r[4].w[0]=mode;c.r[29].w[0]=n+44848;hook_002BF4EC(c); // allocation is observed before the real prologue
 c.r[4].w[0]=n;c.r[5].w[0]=mode;c.r[29].w[0]=n;c.r[31].w[0]=0x2bf544;hook_002BF064(c);
 c.r[29].w[0]=n;c.r[16].w[0]=mode;hook_002BF544(c);
}
void draw_menu(ps2::Cpu &c){c.r[16].w[0]=mf::N;c.r[29].w[0]=mf::DS;common_draw(c);}
void selector(ps2::Cpu &c,unsigned n=mf::N){
 c.budget=1000000;c.r[4].w[0]=n+28;c.r[29].w[0]=n-16;c.r[31].w[0]=0x2bec6c;ps2::st32(n-16,0x2bf5b0);
 native_confirm(c,0,0);check(ps2::ld32(0xadea30)==0,"global pressed RAM mutated");
}
bool reyv_lease_active(){return desktop_input::keyboard_navigation().active(ps2::frame_count(),desktop_input::pointer_bridge().environment());}
void field_stock_pad(ps2::Cpu&,std::uint32_t,std::uint32_t);
void field_stock_move(ps2::Cpu&,std::uint32_t,std::uint32_t);
void field_source_input(){
 using namespace ps2::at1_field_pointer;
 auto &bridge=transport;
 auto &field=co; // the same global coordinator called by the instrumented movement label
 std::memcpy(ram.data(),image.data(),image.size());
 std::fill_n(ram.data()+base,2420,0);
 // After loading Viola Forest the dialogue input mode remains set, while
 // the original pool marks its current index and all five slots unassigned.
 ram[base+2410]=1;ps2::st16(base+2400,0xffff);
 for(unsigned i=0;i<5;++i)ps2::st16(base+i*ps2::at1_dialogue_pointer::stride,0xffff);
 check(field.bind_cold_boot(retail_sha256),"field binding");
 constexpr unsigned camera=0x1400000,cells=0x1500000,records=0x1510000,sp=0x1b00000;
 constexpr Matrix matrix{512,0,0,0,0,512,0,0,2048,1948,1,1,204800,219800,100,100};
 ps2::st32(0x863dd0,0);ps2::st32(0xadea28,0xffff0000u);ps2::st32(0xadea30,0);
 ram[0xadea6a]=ram[0xadea6b]=128;
 ps2::st32(grid,1|(10u<<16)|(10u<<24));ps2::st32(grid+12,cells);
 ram[cells]=1;ps2::st32(cells+4,records);ps2::st32(camera_slot,camera);
 for(unsigned i=0;i<matrix.size();++i)ps2::st32(camera+960+i*4,std::bit_cast<std::uint32_t>(matrix[i]));
 const auto put=[&](unsigned p,Position value){for(unsigned i=0;i<3;++i)ps2::st32(p+4*i,std::bit_cast<std::uint32_t>(value[i]));};
 constexpr Position start{26,0,24};
 constexpr desktop_input::ClientViewport fit{0,0,640,448};
 put(actor+96,start);bridge.publish_environment({true,true,false,54});
 const auto begin=[&](unsigned frame){
   clock_at(frame);ps2::Cpu c{};c.r[29].w[0]=sp;c.r[31].w[0]=0x199130;
   c.r[4].w[0]=actor;c.r[5].w[0]=grid;ps2::st32(sp+8,0x198f60);
   field.field_observe(c,begin_pc);check(field.owner()==Owner::field,"field update not admitted");
 };
 desktop_input::VisualCamera displayed;
 const auto draw=[&]{
   const ps2::scene_source::Matrix identity{{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
   ps2::scene_source::Matrix projection;
   for(unsigned col=0;col<4;++col)for(unsigned row=0;row<4;++row)
     projection[col][row]=std::bit_cast<float>(ps2::ld32(camera+960+4*(col*4+row)));
   std::memcpy(ram.data()+camera+80,identity.data(),sizeof identity);
   std::memcpy(ram.data()+camera+144,projection.data(),sizeof projection);
   ps2::Cpu c{};c.r[29].w[0]=sp-48;c.r[16].w[0]=camera_slot-1344;
   ps2::at1_qmap_atlas::prepare_field_world_camera(c);
   constexpr unsigned unrelated=0x1870000;
   bool capture_ready=false;
   ps2::defer_ram_write(unrelated,4,[&](std::uint8_t *out) {
       capture_ready=true;std::memset(out,0xa5,4);
   });
   ps2::st32(sp-16,draw_done_pc);field.field_observe(c,camera_pc);
   // The first world draw resolves its camera after the field pointer hook.
   const auto* source=ps2::field_camera::resolve(camera);
   check(source!=nullptr,"world draw did not resolve field camera");
   displayed.identity=source->identity;displayed.generation=source->generation;displayed.source_sample=source->sample;
   std::memcpy(displayed.matrix.data(),projection.data(),sizeof projection);
   displayed.x_scale=bridge.environment().widescreen?at1::camera::active_x_scale():1.f;
   c.r[29].w[0]=sp;c.r[31].w[0]=draw_done_pc;field.field_observe(c,draw_done_pc);
   check(!capture_ready,"field input sampled unrelated backdrop RAM");
   check(ps2::ld32(unrelated)==0xa5a5a5a5u && capture_ready,"field input suppressed deferred pixels");
 };
 const auto seal=[&](unsigned frame,unsigned playout=0){clock_at(frame);field.on_frame_submitted(ram,frame,true,playout);};
 const auto present=[&](unsigned frame,bool success,bool viewport_matches=true,unsigned timeline=0) {
   if(success)bridge.shown_scene(timeline,frame,displayed,{},1);
   return field.on_frame_presented(frame,success,viewport_matches,timeline);
 };
 begin(1000);draw();seal(1001);
 begin(1001);draw();seal(1002);
 check(present(1001,false),"field superseded ACK");
 field.frame_boundary(ram);
 check(!bridge.click(1002,43000,43500,false).owned,"unshown field frame published");
 check(present(1002,true),"superseded frame erased replacement ACK");
 begin(1002);
 const auto click=[&](unsigned f){
   const auto result=bridge.click_window(f,421,300,fit,54,false);
   check(result.generation&&!result.buttons,"replacement not clickable or leaked pad input");
 };
 const auto selector=[&]{
   ps2::Cpu c{};c.r[29].w[0]=sp-112;c.r[31].w[0]=drive_pc;
   c.r[17].w[0]=actor;c.r[19].w[0]=grid;c.r[4].w[0]=actor;c.r[5].w[0]=sp-112;c.budget=10000;
   ps2::st32(sp-8,0x199130);put(sp-112,start);
   field_stock_pad(c,0,0);
   check(c.pc==drive_pc,"stock pad did not return to the ordinary field consumer");
   return c;
 };
 const auto next_picture=[&](unsigned f){
   draw();seal(f);check(present(f,true),"next field ACK");begin(f);
 };
 const auto move=[&](ps2::Cpu &c){field_stock_move(c,0,ps2::kMaxDepth);};
 const auto check_pad=[&](unsigned held,unsigned pressed,unsigned lx){
   check(ps2::ld32(0xadea28)==held && ps2::ld32(0xadea30)==pressed && ram[0xadea6a]==lx && ram[0xadea6b]==128,
         "field edited original pad");
 };
 // SDL axis -1 reaches port 0 as byte 127. The retail classifier at
 // 1C1988 leaves the candidate intact; it is neither a held button nor a move.
 ram[0xadea6a]=127;click(1002);
 auto c=selector();
 check(!c.r[2].d[0]&&position(ram,sp-112)==start,"stock field rejected the drift witness as non-neutral");
 move(c);
 check(c.pc==0x1a3b4c&&c.r[31].w[0]==sweep_pc && position(ram,sp-112)[2]>24 && position(ram,actor+96)==start,
       "neutral controller drift swallowed the click before the original field sweep");
 check_pad(0xffff0000u,0,127);
 // Genuine stick motion and keyboard D-pad retain the exact candidate that
 // original code produced. A press edge without motion also wins the tick.
 for(const auto &[lx,held,pressed,manual_move]: {
     std::tuple{220,0xffff0000u,0u,true},std::tuple{128,0xffff0020u,0u,true},
     std::tuple{128,0xffff0000u,0x2000u,false},std::tuple{128,0xffff0000u,0x0200u,false}}) {
   const auto frame=static_cast<unsigned>(ps2::test_frame+1);
   next_picture(frame);click(frame);
   ram[0xadea6a]=lx;ps2::st32(0xadea28,held);ps2::st32(0xadea30,pressed);
   c=selector();const auto candidate=position(ram,sp-112);
   check(bool(c.r[2].d[0])==manual_move,"stock input control did not exercise its expected branch");
   move(c);
   check(c.pc==(manual_move?0x1a3b4cu:0x1c16b0u) && position(ram,sp-112)==candidate,"mouse overrode original manual input");
   check_pad(held,pressed,lx);
   ram[0xadea6a]=127;ps2::st32(0xadea28,0xffff0000u);ps2::st32(0xadea30,0);
   next_picture(frame+1);c=selector();move(c);
   check(c.pc==0x1c16b0&&position(ram,sp-112)==start,"releasing manual input replayed a queued click");
 }
 click(static_cast<unsigned>(ps2::test_frame));
 ps2::st16(base+2400,0); // source dialogue acquires a slot before movement consumption
 c=selector();move(c);
 check(c.pc==0x1c16b0&&position(ram,sp-112)==start,"click leaked into a field lockout");
 ps2::st16(base+2400,0xffff);
 begin(static_cast<unsigned>(ps2::test_frame));
 next_picture(static_cast<unsigned>(ps2::test_frame+1));
 c=selector();move(c);
 check(c.pc==0x1c16b0,"click survived the source event lockout");
 next_picture(static_cast<unsigned>(ps2::test_frame+1));
 click(static_cast<unsigned>(ps2::test_frame));
 c=selector();move(c);
 check(c.pc==0x1a3b4c,"fresh click refused after source event lockout ended");

 constexpr unsigned playout=1u;
 // Retire the visual camera before testing a source which has not been shown.
 bridge.shown_scene(0,ps2::test_frame,{});
 for(unsigned i=0;i<2+playout;++i) {
   const auto f=static_cast<unsigned>(ps2::test_frame+1);
   draw();seal(f);check(present(f,false),"failed field frame was not retired");begin(f);
 }
 for(const unsigned age:{playout,playout+1}) {
   const auto source=static_cast<unsigned>(ps2::test_frame+1);
   const auto now=source+age;
   for(unsigned frame=source;frame<=now;++frame) {draw();seal(frame,playout);begin(frame);}
   check(!bridge.click_window(now,421,300,fit,54,false).generation,"unacknowledged delayed source admitted input");
   bridge.shown_scene(0,source,{},{},playout);
   check(present(source,true),"playout plus scheduling jitter overflowed the input exchange");
   field.frame_boundary(ram);
   click(now);
   c=selector();move(c);
   check(c.pc==0x1a3b4c && position(ram,sp-112)[2]>24 && position(ram,actor+96)==start,
         "exact delayed camera could not drive the original field sweep");
   click(source+playout+3); // The same field and camera are still on screen.
   bridge.shown_scene(0,source,{}); // A replacement output has no authenticated world camera.
   check(!bridge.click_window(source+playout+3,421,300,fit,54,false).generation,
         "missing camera retained an expired field target");
   for(unsigned frame=source+1;frame<=now;++frame)
     check(present(frame,false),"successor retirement lost its pending input source");
   field.frame_boundary(ram);
 }
 const auto retired_source=static_cast<unsigned>(ps2::test_frame+1);
 draw();seal(retired_source);field.reset_timeline(7);
 bridge.shown_scene(0,retired_source,{},{},playout);
 check(!present(retired_source,true) && !bridge.source_history_ticks(retired_source),
       "old timeline reused a delayed input receipt after restore");

 // Aim at the floor near X=18. It is beyond the classic left clip,
 // but it projects to window X=33 with the native 16:9 chart.
 ps2::st32(camera+1008,std::bit_cast<std::uint32_t>(matrix[12]-116.f*512.f));
 at1::camera::publish_x_scale(at1::camera::wide_x_scale);
 bridge.publish_environment({true,true,true,55,1280,720,1280,720});
 begin(retired_source);draw();
 const auto wide_frame=retired_source+1;
 seal(wide_frame);bridge.shown_scene(7,wide_frame,{});
 check(present(wide_frame,true,true,7),"wide field ACK");
 begin(wide_frame);
 const auto side=bridge.click_window(wide_frame,33,523,{0,0,1280,720},55,false);
 check(side.generation&&!side.buttons,"shown 16:9 field did not admit its side");
 c=selector();move(c);
 check(c.pc==0x1a3b4c && position(ram,sp-112)[0]<start[0] && position(ram,actor+96)==start,
       "16:9 side click did not drive the original collision sweep");
 field.cancel();
}
// Invalid dispatch keys and drifted source instructions must retire an admitted
// menu, including its ability to accept a later matching source address.
void menu_dispatch_refusal() {
 std::memcpy(ram.data(),image.data(),image.size());
 for(unsigned pc:keyboard_hook_pcs) {
  for(bool corrupt:{false,true}) {
   desktop_input::PointerBridge pointer;
   ps2::at1_dialogue_pointer::Bridge dialogue("");
   ps2::at1_desktop_pointer::Coordinator target(pointer,dialogue);
   check(target.bind_cold_boot(retail_sha256),"dispatch refusal boot");
   pointer.publish_environment({true,true,false,1});clock_at(1);mf::fixture();
   ps2::Cpu c{};c.r[29].w[0]=mf::N+44848;target.before_instruction(c,0x2bf4ec,ram);
   c.r[4].w[0]=mf::N;c.r[5].w[0]=0;c.r[29].w[0]=mf::N;c.r[31].w[0]=0x2bf544;
   target.before_instruction(c,0x2bf064,ram);target.before_instruction(c,0x2bf544,ram);
   check(target.main_menu_binding().active,"dispatch refusal fixture lacks active menu");
   const auto instruction=ps2::ld32(pc);const auto before=c;
   if(corrupt)ps2::st32(pc,instruction^1u);
   target.menu_keyboard_observe(c,corrupt?pc:pc+1,ram);
   if(corrupt)ps2::st32(pc,instruction);
   check(std::memcmp(&before,&c,sizeof(c))==0,"dispatch refusal changed CPU");
   check(!target.main_menu_binding().active&&target.owner()==Owner::none,"invalid keyboard dispatch retained menu");
   c.r[29].w[0]=mf::N+44848;target.before_instruction(c,0x2bf4ec,ram);
   c.r[4].w[0]=mf::N;c.r[5].w[0]=0;c.r[29].w[0]=mf::N;c.r[31].w[0]=0x2bf544;
   target.before_instruction(c,0x2bf064,ram);target.before_instruction(c,0x2bf544,ram);
   check(!target.main_menu_binding().active,"repaired dispatch source resurrected cancelled session");
  }
 }
}
void shifted_dialogue_input() {
    namespace side=::at1::dialogue_scene;
    fixture();check(co.bind_cold_boot(retail_sha256),"binding");birth();
    transport.publish_environment({true,true,true,1});
    const auto scale=::at1::camera::x_scale({1680,720});
    ::at1::camera::publish_x_scale(scale);
    side::source_now.store(+[]()->std::uint64_t {return ps2::test_frame+1;});
    side::enqueue.store(+[](side::Edge,const side::Ticket &) {return true;});
    const auto draw=[&](unsigned frame) {
        side::begin(SLOT,SP,0,{{102,203,224,259},-190,102});
        draw_dialogue();
        const auto ticket=side::producer::open.ticket;
        side::admit_body(SLOT,SP,0,true);side::leave(SP,SLOT,0,true);
        submit(frame);
        check(ticket.source==frame && ticket.serial,"native draw lost relocation identity");
        return side::Receipt{frame,ticket.serial,SLOT,ticket.placement.shift(scale).value(),scale,100+frame,frame};
    };
    const auto complete=[&](unsigned frame,const side::Receipt &receipt,bool success=true) {
        const auto geometry=rendered_geometry(frame,receipt);
        bool acked=false;
        std::thread render([&]{
            if(success){transport.shown_scene(0,frame,{},geometry);fixture_visible_geometry=geometry;}
            acked=co.on_frame_presented(frame,success,true,0,geometry);
        });
        render.join();
        check(acked,"exact shift ACK did not reach source mailbox");
        flush();
    };
    auto receipt=draw(11);
    auto wrong=receipt;wrong.serial++;
    complete(11,wrong);check(!session().presented(),"wrong-ticket ACK published dialogue");
    receipt=draw(12);
    complete(12,{});check(!session().presented(),"missing native receipt published the original rect");
    receipt=draw(13);
    complete(13,receipt,false);check(!session().presented(),"failed surface published relocated dialogue");
    receipt=draw(14);
    check(!session().presented(),"relocated pointer was visible before the actual ACK");
    complete(14,receipt);
    // The renderer first projects the original chrome, then adds its common
    // float displacement. Folding dx into a double source projection changes
    // the result at non-binary aspect ratios (notably this 21:9 case).
    const ::at1::ui_coordinates::source::HorizontalPlacement placement{1680,scale,receipt.dx};
    const auto displayed_left=(::at1::camera::project_x(102.,640,scale)+placement.projected_delta())*65536./640.;
    check(session().presented() && session().presented()->rect.left==102 && fixture_visible_geometry &&
          std::abs(fixture_visible_geometry->bounds[0].left-displayed_left)<1e-6,
          "displayed shift changed source bounds or lost rendered hit geometry");

    receipt=draw(15);
    complete(15,{});
    const auto newer=draw(16);
    wrong=receipt;wrong.scanout=16;wrong.serial=newer.serial;
    complete(16,wrong);
    check(!session().presented(),"new draw serial authenticated the retained author");

    receipt=draw(17);
    complete(17,{},false); // author 17 was painted but its scanout was superseded
    auto current=draw(18);
    check(current.serial!=receipt.serial && !session().presented(),
          "retained snapshot was visible without its own scanout");
    receipt.scanout=18;
    complete(18,receipt);
    check(session().presented() && session().presented()->frame==17 && fixture_visible_geometry &&
          fixture_visible_geometry->identity.source==17 && fixture_visible_geometry->image==receipt.generation &&
          session().presented()->side_serial==receipt.serial && session().presented()->rect.left==102,
          "scanout failed to publish the exact previous painted author");
    dclick(int(std::ceil(::at1::camera::project_x(110.,640,scale))),220);
    consumer();check(ram[SLOT+95]==2,"old baseline rect consumed shifted dialogue");
    dclick(int(std::ceil(::at1::camera::project_x(110.+receipt.dx,640,scale))),220);
    consumer();check(ram[SLOT+95]==8,"relocated point did not enter the native body consumer");

    fixture();birth();
    receipt=draw(19);
    complete(19,{});
    birth(); // same storage with a new native lifetime
    current=draw(20);
    receipt.scanout=20;
    complete(20,receipt);
    check(!session().presented(),"a new balloon lifetime adopted the old bank's author");
}
void menu_backdrop_art(ps2::at1_widescreen::Patch &patch,unsigned frame) {
 namespace writer=ps2::at1_ui_screen;
 namespace coord=::at1::ui_coordinates::source;
 namespace material=ps2::scene_source;
 using ps2::screen_source::Draw;
 static std::vector<Draw> submitted;
 const auto previous=ps2::screen_source::submit.exchange(+[](ps2::Cpu &,const Draw &draw) {
  submitted.push_back(draw);return true;
 });
 constexpr unsigned sp=0x1e00000,gx=coord::gs_origin_x*16,gy=coord::gs_origin_y*16;
 const auto prepare=[&](unsigned descriptor) {
  ps2::Cpu c{};
  c.r[29].w[0]=sp;
  c.r[17].w[0]=ps2::ld32(descriptor);
  c.r[18].w[0]=ps2::ld16(c.r[17].w[0]);
  c.r[20].w[0]=gx+ps2::ld16(descriptor+4)*16;
  c.r[21].w[0]=gy+ps2::ld16(descriptor+6)*16;
  ps2::st64(sp+40,descriptor);
  ps2::st64(sp+48,0x114a70);
  ps2::st64(sp+80,0x118b90);
  ps2::st64(sp+2312,0x1163f4);
  ps2::st64(sp+2352,0x11907c);
  ps2::st64(sp+2368,0x2bf88c);
  return c;
 };
 ps2::st64(0xa7a778,0x3f8000005f434241ULL);
 ps2::st32(0xa7a798,0x182);
 constexpr unsigned left[]{0x4194c0,0x4194f0,0x419580,0x4192b0};
 constexpr unsigned right[]{0x418f80,0x419670,0x419610};
 constexpr unsigned inner[]{gx,gx+coord::width*16};
 constexpr unsigned outer[]{gx-1707,gx+coord::width*16+1707};
 check(patch.begin_frame(frame),"menu background fixture did not own a frame");
 const auto verify=[&](unsigned side,const auto &rows) {
  unsigned top=gy;
  for(const auto descriptor:rows) {
   auto c=prepare(descriptor);
   auto draw=writer::sprite(c,writer::Writer::sprite);
   draw.frame=frame;
   draw.hud.emplace();
   auto &context=draw.material.contexts[0];
   context.fields=material::WorldMaterialContext::blend|material::WorldMaterialContext::test;
   context.blend_value=0x85;
   context.test_value=0x5000;
   submitted.clear();
   patch.submit_screen(c,draw);
   check(submitted.size()==2,"authored menu edge failed to submit its extension");
   const auto &original=submitted[0],&edge=submitted[1];
   check(original.hud && !edge.hud && edge.frame==draw.frame && edge.texture==draw.texture &&
         edge.material.contexts[0].fields==context.fields &&
         edge.material.contexts[0].blend_value==context.blend_value &&
         edge.material.contexts[0].test_value==context.test_value &&
         edge.material.second_context==original.material.second_context,
         "extension changed the texture owner, retired state, or pointer evidence");
   const auto &start=draw.vertices[0],&end=draw.vertices[1];
   const auto u=side?end.u-16:start.u;
   check(edge.vertices[0].x==(side?inner[side]:outer[side]) &&
         edge.vertices[1].x==(side?outer[side]:inner[side]) &&
         edge.vertices[0].u==u && edge.vertices[1].u==u && start.y==top,
         "extension overlapped the center, sampled an atlas neighbor, or left a gap");
   for(unsigned i=0;i<2;++i) {
    const auto &source=draw.vertices[i];
    check(writer::xyz(original.vertices[i])==writer::xyz(source) &&
          writer::uv(original.vertices[i])==writer::uv(source) &&
          original.vertices[i].rgba==source.rgba &&
          edge.vertices[i].y==source.y && edge.vertices[i].v==source.v &&
          edge.vertices[i].z==source.z && edge.vertices[i].rgba==source.rgba,
          "extension changed the original chart or lost source V, tint or depth");
   }
   top=end.y;
  }
  check(top==gy+coord::height*16,"extension did not reach the bottom of the chart");
 };
 for(const unsigned caller:{0x2bef44u,0x2c494cu}) {
  ps2::st64(sp+2432,caller);
  ps2::st64(sp+2448,caller==0x2bef44?0x2bf654:0);
  verify(0,left);verify(1,right);
 }
 auto c=prepare(left[0]);
 auto draw=writer::sprite(c,writer::Writer::sprite);
 const auto unchanged=[&](const char *failure) {
  submitted.clear();patch.submit_screen(c,draw);check(submitted.size()==1,failure);
 };
 ps2::st64(sp+2432,0x2bef44);ps2::st64(sp+2448,0x2befe4);
 unchanged("fade reused the menu background extension");
 ps2::st64(sp+2432,0x2ccc10);
 unchanged("another parent reused the menu background extension");
 ps2::st64(sp+2432,0x2c494c);
 draw.vertices[0].x+=16;
 unchanged("moving menu artwork was extended from the settled position");
 draw.vertices[0].x-=16;
 ::at1::camera::publish_x_scale(::at1::camera::classic_x_scale);
 unchanged("4:3 menu emitted a widescreen extension");
 patch.finish_frame(frame);
 ps2::screen_source::submit.store(previous);
}
void docked_menu_art(const char *elf_path){
 fixture();
 std::ifstream input(elf_path,std::ios::binary);
 const std::vector<std::uint8_t> elf((std::istreambuf_iterator<char>(input)),{});
 ps2::at1_widescreen::Patch patch;
 std::string error;
 check(patch.bind_cold_boot(elf,error),error.c_str());
 constexpr unsigned widget=mf::DS-16-48-2224;
 constexpr unsigned origin=1728*16;
 ps2::st64(widget+2216,0x1163f4);ps2::st64(widget+2256,0x11907c);ps2::st64(widget+2272,0x2bedf4);
 unsigned frame=0;
 for(const int mode:{0,1,2}){
  mf::fixture(mode);
  for(const unsigned kind:{0u,1u}){
   ps2::Cpu c{};const unsigned bytes=kind==0?144u:160u;
   const auto leaf=widget-bytes;c.r[29].w[0]=leaf;
   ps2::st32(leaf+bytes-40,mf::T);ps2::st64(leaf+bytes-8,0x117e68);
   ps2::screen_source::Draw source;
   source.count=2;source.vertices[0].x=origin+34*16;source.vertices[1].x=origin+54*16;
   auto classic=source;patch.screen_draw(c,0x412270,kind,classic);
   check(classic.vertices[0].x==source.vertices[0].x,"classic field menu plate moved");
   // Invert the centered 640-wide projection at its left edge. Source
   // displacements truncate to integer pixels before conversion to GS 12.4.
   for(auto [scale,offset]:{std::pair{1.f,0},std::pair{.75f,-106*16},std::pair{.5f,-320*16}}) {
    ::at1::camera::publish_x_scale(scale);
    check(patch.begin_frame(++frame),"field menu frame failed");
    auto moved=source;patch.screen_draw(c,0x412270,kind,moved);
    check(moved.vertices[0].x==unsigned(int(source.vertices[0].x)+offset) &&
          moved.vertices[1].x==unsigned(int(source.vertices[1].x)+offset),
          "field menu cap/fill ignored the configured aspect");
    ps2::st64(mf::N-8,0x2bf668);
    auto foreign=source;patch.screen_draw(c,0x412270,kind,foreign);
    check(foreign.vertices[0].x==source.vertices[0].x,"a recycled row template moved in a foreign call");
    ps2::st64(mf::N-8,0x2bf688);
    patch.finish_frame(frame);
   }
  }
 }
 // Drive actual source row draws in both aspects. Untagged decorative art
 // may clip without retiring the visible interactive row bodies.
 const bool hud_enabled=::at1::hud_source::enabled.exchange(true);
 for(const float scale:{1.f,::at1::camera::wide_x_scale}) {
  mf::fixture(0);
  ::at1::camera::publish_x_scale(scale);
  check(patch.begin_frame(++frame),"field menu evidence frame");
  fixture_geometry::begin({frame,10,17,0,unsigned(Owner::main_menu)},1);
  ps2::Cpu c{};const unsigned sp=widget-160;c.r[29].w[0]=sp;
  ps2::st64(sp+152,0x117e68);ps2::st32(sp+120,ps2::at1_crafting_pointer::menu_template+96);
  ps2::screen_source::Draw draw{};draw.frame=frame;draw.count=2;
  for(unsigned row=0;row<ps2::ld32(mf::N+12);++row) {
   ps2::st32(widget+2232,row);
   auto cap=c;cap.r[29].w[0]=widget-144;
   auto decoration=draw;patch.screen_draw(cap,0x412248,0,decoration);
   check(!decoration.hud && fixture_geometry::parts==row,"decorative cap entered menu row evidence");
   auto body=draw;patch.screen_draw(c,0x412234,1,body);
   check(body.hud && body.hud->first.reserved==row && !fixture_geometry::refused,"missing menu row body");
  }
  auto duplicate=draw;patch.screen_draw(c,0x412234,1,duplicate);
  check(fixture_geometry::refused,"duplicate row completed menu evidence");
  fixture_geometry::cancel();patch.finish_frame(frame);
 }
 ::at1::hud_source::enabled.store(hud_enabled);
 menu_backdrop_art(patch,frame+1);
}
int main(int argc,char **argv){try{
 check(argc==2 || argc==3 || argc==4,"image argument");std::ifstream input(argv[1],std::ios::binary);
 image.resize(ps2::kRamSize);input.read(reinterpret_cast<char*>(image.data()),image.size());check(bool(input),"RAM image");
 if(argc==4){
  check(std::string_view(argv[2])=="menu-art","unknown fixture mode");
  docked_menu_art(argv[3]);std::cout<<"wide field menu artwork PASS\n";return 0;
 }
 if(argc==3){
  if(std::string_view(argv[2])=="dispatch"){menu_dispatch_refusal();std::cout<<"menu dispatch refusal PASS\n";return 0;}
  if(std::string_view(argv[2])=="dialogue-side"){shifted_dialogue_input();std::cout<<"dialogue side ACK PASS\n";return 0;}
  check(std::string_view(argv[2])=="field","unknown fixture mode");field_source_input();std::cout<<"source field input PASS\n";return 0;
 }
 fixture();check(co.bind_cold_boot(retail_sha256),"binding");transport.publish_environment({true,true,false,1});birth();
 // Native draw happens in interval 10; vblank increments BEFORE post header 11.
 // A real ACK queues only: even the host publication waits for the EE flush.
 constexpr auto unrelated=ps2::kRamSize-32;
 unsigned capture=0;
 ps2::defer_ram_write(unrelated,1,[&](std::uint8_t *out) {*out=0x5a;++capture;});
 draw_dialogue();submit(11);check(ack(11),"matching render ACK");
 check(!transport.click(11,100,100,false).owned,"render callback published/called EE bridge");
 co.frame_boundary(ps2::guest_source_ram());
 check(co.owner()==Owner::dialogue&&session().presented()&&session().presented()->frame==11,"EE ACK old snapshot");
 dclick();consumer();check(ram[SLOT+95]==8&&ram[base+2415]==0,"typing did not use original consumer");
 check(capture==0,"live dialogue draw or click joined unrelated GPU work");
 check(ps2::ld8(unrelated)==0x5a && capture==1,"dialogue lost the later deferred write");
 consumer();check(ram[base+2415]==0,"duplicate typing+advance");
 draw_dialogue();submit(12);ack(12);flush();dclick();consumer();check(ram[base+2415]==1,"original dialogue advance");
 // Same slot/text ABA is a real native birth, not a frame-generated identity.
 fixture();birth();auto generation=session().native_generation(SLOT);draw_dialogue();submit(13);ack(13);flush();dclick();birth();
 check(session().native_generation(SLOT)>generation,"ABA native generation");consumer();check(ram[SLOT+95]==2,"old click survived birth");
 // ACK11 geometry cannot be replaced with newest geometry. Both draws share
 // native lifetime and slot identity; changing only final x proves exact copying.
 draw_dialogue();submit(14);
 {ps2::Cpu moved{};moved.r[17].w[0]=SLOT+16;moved.r[15].w[0]=0x58efe0;moved.r[29].w[0]=SP;moved.r[6].w[0]=130;moved.r[7].w[0]=203;co.before_draw(moved,ram);co.after_draw(moved,ram);}
 submit(15);ack(14);flush();
 check(session().presented()&&session().presented()->frame==14&&session().presented()->rect.left==102,"newest draw substituted for ACK");
 check(!ack(14),"duplicate ACK");ack(15,false);flush();
 check(session().presented()&&session().presented()->frame==14&&session().presented()->rect.left==102,
       "failed surface replaced the still-visible dialogue author");
 // Named/tail body is the same proven primitive, not full-viewport confirm.
 fixture();birth();named();submit(16);ack(16);flush();check(session().presented()&&session().presented()->rect.top==179,"named final body");
 dclick(10,10);consumer();check(ram[SLOT+95]==2,"outside named body confirmed");
 // Resize/focus/wide cancel publication/queue without inventing births.
 dclick();transport.publish_environment({true,true,false,2});consumer();check(ram[SLOT+95]==2,"resize kept queued click");
 named();submit(17);ack(17);flush();transport.publish_environment({true,false,false,2});consumer();check(co.owner()==Owner::none,"focus ownership");
 transport.publish_environment({true,true,true,2});
 const auto scale=at1::camera::x_scale(at1::camera::drawable_aspect(1680,720,true));
 at1::camera::publish_x_scale(scale);
 draw_dialogue();submit(18);ack(18);flush();
 check(co.owner()==Owner::dialogue&&session().presented()&&
       session().presented()->context.x_scale==scale,"matching wide dialogue ACK");
 dclick(110,220);consumer();check(ram[SLOT+95]==2,"unprojected wide click");
 const auto shown=at1::camera::project_x(110.,640,scale);
 dclick(int(std::ceil(shown)),220);consumer();check(ram[SLOT+95]==8,"projected wide click");
 at1::camera::publish_x_scale(at1::camera::classic_x_scale);
 transport.publish_environment({true,true,false,3});
 // Higher active EVD wins over enabled current dialogue; shared native selector
 // changes only native focus, executes original confirm, never copies result=1.
 fixture();birth();ef::fixture();ram[ef::D+1110]=0;ps2::Cpu c{};c.budget=1000000;
 c.r[4].w[0]=ef::D;c.r[5].w[0]=0;hook_0018BDD0(c);ram[ef::D+1110]=1;
 c.r[16].w[0]=ef::M;c.r[29].w[0]=ef::SP;common_draw(c);submit(19);ack(19);flush();check(co.owner()==Owner::choice,"EVD precedence");
 // Queued mouse activation must not replace a simultaneous native cancel,
 // nor replay once that native edge has been consumed by the original selector.
 for(unsigned pad_address:{0xadea30u,0xadea28u}){ dclick(110,297);ps2::st32(pad_address,0x4000);
 c.budget=1000000;c.r[4].w[0]=ef::M+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;native_confirm(c,0,0);
 check((pad_address==0xadea30u?c.r[2].w[0]==2:c.r[2].w[0]!=1)&&ps2::ld16(ef::M+1058)==0&&ps2::ld32(pad_address)==0x4000,"choice mouse overrode native cancel/focus");
 ps2::st32(pad_address,0);c.r[4].w[0]=ef::M+28;c.r[29].w[0]=SP;native_confirm(c,0,0);
 check(c.r[2].w[0]!=1&&ps2::ld16(ef::M+1058)==0,"choice queued click replayed native cancel");}

 transport.hover_window(ps2::test_frame,110,297,{0,0,640,448},transport.environment().viewport_revision);
 c.budget=1000000;c.r[4].w[0]=ef::M+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;native_confirm(c,0,0);
 check(c.r[2].w[0]!=1&&ps2::ld16(ef::M+1058)==2,"EVD hover must move the original row without selecting a reply");
 ps2::st32(0xadea28,0xffff0000u);
 dclick(110,297);c.r[4].w[0]=SLOT;check(co.pressed_read(c,ram,0)==0,"dialogue stole choice click");
 c.r[4].w[0]=ef::M+30;
 check(co.selector_pressed(c,0)==0 && ps2::ld16(ef::M+1058)==2,"foreign selector consumed choice click");
 const auto choice_revision=ps2::ram_revision::stamp(ef::M+1058,2,true);
 ps2::defer_ram_write(unrelated,1,[&](std::uint8_t *out){*out=0x73;++capture;});
 c.budget=1000000;c.r[4].w[0]=ef::M+28;c.r[29].w[0]=SP;c.r[31].w[0]=0x11111110;native_confirm(c,0,0);
 check(c.r[2].w[0]==1&&ps2::ld16(ef::M+1058)==2&&ps2::ld32(0xadea28)==0xffff0000u,"real EVD selector under neutral pad");
 check(ps2::ram_revision::stamp(ef::M+1058,2,false)>choice_revision,"choice focus bypassed guest write tracking");
 check(capture==1 && ps2::ld8(unrelated)==0x73 && capture==2,"choice selector joined unrelated capture");
 c.r[4].w[0]=ef::M+28;c.r[29].w[0]=SP;native_confirm(c,0,0);
 check(c.r[2].w[0]!=1,"consumed choice repeated before native result");
 ps2::st32(0xadea28,0);
 // Real main-menu builder, higher than still-active EVD; source mode/owner
 // restored only by native resume, never an arbitrary parent-supplied generation.
 transport.publish_environment({true,true,false,3});
 mf::fixture();start_menu(c);auto menu_gen=co.main_menu_binding().generation;check(menu_gen!=0,"main-menu native builder birth");
 check(!desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"unpresented menu inherited navigation");
 draw_menu(c);submit(20);ack(20);flush();check(co.owner()==Owner::main_menu,"main-menu precedence");
 check(desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"presented main menu lacks navigation");
 for(unsigned poll=0;poll<120;++poll){flush();check(desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"held menu permit oscillated");}
 ps2::st32(0xadea28,0xffff0000u);
 transport.hover_window(ps2::test_frame,40,108,{0,0,640,448},3);selector(c);
 check(c.r[2].w[0]!=1&&ps2::ld16(mf::N+1058)==2,"main-menu hover must focus without confirming");
 transport.hover_window(ps2::test_frame,240,81,{0,0,640,448},3);selector(c);
 check(c.r[2].w[0]!=1&&ps2::ld16(mf::N+1058)==2,"off-row motion must preserve the selected item");
 const auto menu_revision=ps2::ram_revision::stamp(mf::N+1058,2,true);
 ps2::defer_ram_write(unrelated,1,[&](std::uint8_t *out){*out=0x74;++capture;});
 dclick(40,81);selector(c);check(c.r[2].w[0]==1&&ps2::ld16(mf::N+1058)==1&&ps2::ld16(mf::N+1082)==14&&ps2::ld32(0xadea28)==0xffff0000u,"coordinate actual ID14 under neutral pad");
 check(ps2::ram_revision::stamp(mf::N+1058,2,false)>menu_revision,"main-menu focus bypassed guest write tracking");
 check(capture==2 && ps2::ld8(unrelated)==0x74 && capture==3,"main-menu selector joined unrelated capture");
 ps2::st32(0xadea28,0);
 check(!desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"consumed menu retained navigation");
 // Native accepted result retires the interval before its recursive dispatcher.
 c.r[29].w[0]=mf::N;c.r[18].w[0]=mf::N;native_main_result(c,0,0);
 check(native_dispatch_id==14&&co.owner()==Owner::none,"original mapping did not dispatch ID14/suspend");
 c.r[4].w[0]=14;c.r[29].w[0]=mf::N;hook_002BF4EC(c);flush();check(co.owner()==Owner::none,"recipe dispatcher adopted parent/menu/EVD");
 // End the native recursive frame, then resume the parent's actual return seam.
 c.r[29].w[0]=mf::N-44848;hook_002BF6CC(c);
 c.r[29].w[0]=mf::N;c.r[18].w[0]=mf::N;hook_002BF5DC(c);flush();check(co.main_menu_binding().generation>menu_gen&&co.owner()==Owner::main_menu,"native recursion resume");
 check(!desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"new resume inherited old permit");
 mf::fixture();draw_menu(c);submit(21);ack(21);flush();
 check(desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"new resume ACK did not rearm");
 desktop_input::keyboard_navigation().revoke();flush();
 check(!desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"host revoke resurrected by menu refresh");
 dclick(40,81);
 c.r[29].w[0]=mf::N;hook_002BF6AC(c);selector(c);check(c.r[2].w[0]!=1,"close kept main-menu click");
 c.r[29].w[0]=mf::N;hook_002BF6CC(c); // outer stack lifetime retired
 c.r[5].w[0]=ef::D;hook_00195D74(c); // retire underlying EVD
 // Three immutable nonconsecutive tokens, mailbox overrun/no-draw and failure.
 fixture();birth();clock_at(21);draw_dialogue();submit(22);clock_at(24);draw_dialogue();submit(25);clock_at(27);draw_dialogue();submit(28);
 check(ack(22)&&ack(25)&&ack(28),"bounded mailbox frames");flush(); // old ACKs expire, fail closed
 fixture();birth();draw_dialogue();submit(29);ack(29);flush();check(session().presented(),"fresh after stale ACKs");
 submit(30);ack(30);flush();check(!session().presented(),"empty frame reused latest draw");
 draw_dialogue();submit(31);draw_dialogue();submit(32);draw_dialogue();submit(33);draw_dialogue();submit(34);
 check(ack(31)&&ack(34),"saturated queue lost a real display callback");flush();
 check(fixture_visible_geometry && session().presented(),"saturated queue lost its displayed dialogue geometry");
 draw_dialogue();submit(35);ack(35);flush();check(session().presented(),"overrun recovery");
 dclick();ps2::test_run=36;consumer();check(ram[SLOT+95]==2,"frame clocks drift did not refuse");ps2::test_run=35;
 // Published host context is authoritative at EVERY AOT/input seam; no seal
 // is needed for a focus/geometry cancellation. Default unpublished fixtures
 // above still exercise the explicit EE environment API.
 transport.publish_environment({true,true,false,4});flush();
 draw_dialogue();submit(36);ack(36);flush();check(session().presented(),"host environment did not enable draw");
 dclick();transport.publish_environment({true,false,false,4});consumer();
 check(co.owner()==Owner::none&&ram[SLOT+95]==2,"host focus failed immediate input cancellation");
 transport.publish_environment({true,true,false,5});draw_dialogue();submit(37);ack(37);flush();
 dclick();transport.publish_environment({true,true,false,6});consumer();
 check(ram[SLOT+95]==2&&!session().presented(),"host viewport failed immediate input cancellation");
 // Rendering may trail EE by two frames. The open capture token is EE+1,
 // but ACK freshness AND original-consumer freshness use the current EE frame.
 transport.publish_environment({true,true,false,7});fixture();birth();clock_at(37);
 draw_dialogue();submit(38);draw_dialogue();submit(39);draw_dialogue();submit(40);
 check(ack(38),"two-frame render ACK missing");
 // Native speaker tracking updates its target anchor each animation tick;
 // the final drawn/smoothed body position at +48/+52 is unchanged here.
 ps2::st32(SLOT+20,209);ps2::st32(SLOT+24,241);flush();
 check(session().presented()&&session().presented()->frame==38,"capture token aged valid two-frame ACK");
 dclick();consumer();check(ram[SLOT+95]==8&&ps2::ld32(0xadea30)==0,"two-frame original consumer rejected or leaked global confirm");
 // Retire the other outstanding ACKs before the independent held-image case.
 transport.publish_environment({true,true,false,8});flush();
 draw_dialogue();submit(41);draw_dialogue();submit(42);draw_dialogue();submit(43);
 check(ack(41),"age-three ACK mailbox missing");clock_at(44);flush();
 check(session().presented()&&session().presented()->frame==41&&transport.image_current(fixture_visible_geometry),
       "exact still-visible dialogue expired solely because its source age reached three");
 // A first ACK grants keyboard navigation for the authenticated source
 // lifetime, independently of the short-lived click image. Real advancing
 // frames and selector evaluations must not turn a held direction into pulses.
 transport.publish_environment({true,true,false,9});
 mf::fixture();start_menu(c);draw_menu(c);submit(45);ack(45);flush();
 check(desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"keyboard lifetime first ACK");
 for(unsigned f=46;f<166;++f){
   clock_at(f);flush();
   c.r[4].w[0]=mf::N+28;c.r[29].w[0]=mf::N-32;c.r[31].w[0]=0x2bec6c;ps2::st32(mf::N-16,0x2bf5b0);
   check(co.selector_pressed(c,ram,0x1000)==0x1000,"keyboard operand changed");
   check(desktop_input::keyboard_navigation().active(f,transport.environment()),"advancing held keyboard permit oscillated");
 }
 transport.publish_environment({true,false,false,9});flush();
 check(!desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"focus loss retained main keyboard permit");
 transport.publish_environment({true,true,false,9});flush();
 check(!desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"focus regain invented main keyboard ACK");
 // Wide source ACK uses left-docked coordinates for the whole field menu.
 // The authored size is unchanged and the former right extent must miss.
 ::at1::camera::publish_x_scale(::at1::camera::wide_x_scale);
 transport.publish_environment({true,true,true,10});flush();
 check(!desktop_input::keyboard_navigation().active(ps2::test_frame,transport.environment()),"wide change inherited ACK");
 check(!transport.click(165,12288,12000,false).owned,"wide change inherited pointer ACK");
 draw_menu(c);submit(166);ack(166);flush();
 check(co.owner()==Owner::main_menu&&desktop_input::keyboard_navigation().active(166,transport.environment()),"wide keyboard source ACK missing");
 const auto old_focus=ps2::ld16(mf::N+1058);
 check(fixture_visible_geometry && fixture_visible_geometry->count>1,"wide menu receipt missing");
 const auto moved_row=fixture_visible_geometry->bounds[1];
 check(moved_row.left<8192 && moved_row.right<25472,"wide menu retained its central chart");
 c.r[4].w[0]=mf::N+28;c.r[29].w[0]=mf::N-32;c.r[31].w[0]=0x2bec6c;ps2::st32(mf::N-16,0x2bf5b0);
 for(int x : {int(std::ceil(moved_row.left))-1,int(std::ceil(moved_row.right)),25472,57344}) {
  check(transport.click(166,x,12000,false).owned,"wide ACK surface missing");
  check(co.selector_pressed(c,ram,0)==0 && ps2::ld16(mf::N+1058)==old_focus,"wide outside half-open edge activated row");
 }
 for(unsigned f=167;f<287;++f){clock_at(f);flush();check(co.selector_pressed(c,ram,0x1000)==0x1000,"wide keyboard operand changed");
 check(desktop_input::keyboard_navigation().active(f,transport.environment()),"wide keyboard lease oscillated");}
 transport.publish_environment({true,false,true,10});flush();
 check(!desktop_input::keyboard_navigation().active(286,transport.environment()),"wide focus retained lease");
 transport.publish_environment({true,true,true,10});flush();
 check(!desktop_input::keyboard_navigation().active(286,transport.environment()),"wide focus regain invented ACK");
 draw_menu(c);clock_at(287);co.on_frame_submitted(ram,287,false);ack(287);flush();
 check(!transport.click(287,12288,12000,false).owned,"fallback aspect published wide geometry");
 check(desktop_input::keyboard_navigation().active(287,transport.environment()),"fallback aspect revoked coordinate-independent keyboard lease");
 draw_menu(c);submit(288);ack(288);flush();
 dclick(40,81);selector(c);
 check(c.r[2].w[0]==1 && ps2::ld16(mf::N+1058)==1 && ps2::ld16(mf::N+1082)==14,"wide mapped click failed original native selector");
 check(!transport.click(288,12288,12000,false).owned,"wide duplicate consumed surface");
 c.r[29].w[0]=mf::N;hook_002BF6AC(c);flush();
 check(!desktop_input::keyboard_navigation().active(288,transport.environment()),"wide menu close retained lease");
 c.r[29].w[0]=mf::N;hook_002BF6CC(c); // retire outer menu, then enter real EVD owner
 transport.publish_environment({true,true,false,11});ef::fixture();ram[ef::D+1110]=0;
 c.r[4].w[0]=ef::D;c.r[5].w[0]=0;hook_0018BDD0(c);ram[ef::D+1110]=1;flush();
 check(!desktop_input::keyboard_navigation().active(288,transport.environment()),"EVD inherited main lease");
 c.r[16].w[0]=ef::M;c.r[29].w[0]=ef::SP;common_draw(c);submit(289);ack(289);flush();
 check(co.owner()==Owner::choice&&desktop_input::keyboard_navigation().active(289,transport.environment()),"EVD source ACK lacks keyboard");
 for(unsigned f=290;f<409;++f){clock_at(f);flush();c.r[4].w[0]=ef::M+28;
 check(co.selector_pressed(c,ram,0x4000)==0x4000,"EVD keyboard changed original operand");
 check(desktop_input::keyboard_navigation().active(f,transport.environment()),"EVD advancing lease oscillated");}
 transport.publish_environment({true,false,false,11});flush();
 check(!desktop_input::keyboard_navigation().active(408,transport.environment()),"EVD focus retained lease");
 transport.publish_environment({true,true,false,11});flush();
 check(!desktop_input::keyboard_navigation().active(408,transport.environment()),"EVD regain invented ACK");
 c.r[16].w[0]=ef::M;c.r[29].w[0]=ef::SP;common_draw(c);submit(409);ack(409);flush();
 check(desktop_input::keyboard_navigation().active(409,transport.environment()),"EVD fresh ACK missing");
 c.r[5].w[0]=ef::D;hook_00195D74(c);flush();
 check(!desktop_input::keyboard_navigation().active(409,transport.environment()),"EVD teardown retained lease");
 // Equipment is a distinct source-owned frame, not an inherited main-menu
 // permit. Its nested native framework stack controls exclusive ownership.
 transport.publish_environment({true,true,false,12});
 c={};c.r[4].w[0]=6;c.r[29].w[0]=mf::N+44848;hook_002BF4EC(c);
 constexpr unsigned ES=mf::N-32,EO=ES-100368,EW=EO+1632,SELECTOR=EW+42912;
 c.r[29].w[0]=ES;c.r[31].w[0]=0x2bf3a4;equipment_hook_00310588(c);
 std::fill(ram.begin()+EO,ram.begin()+ES,0);
 ps2::st32(ES-16,0x2bf3a4);ps2::st32(EO+8,EO);
 ps2::st32(EO+12,0x30d89c);ps2::st32(EO+16,0x30daa8);ps2::st32(EO+20,0x30daf4);ps2::st32(EO+24,0x30dafc);
 constexpr unsigned init[]={0x30dde8,0x30e284,0x30e9b8,0x30f188,0x30f5f4,0x30fc38,0x310094,0x310340};
 constexpr unsigned equipment_inputs[]={0x30e0b4,0x30e668,0x30ebd8,0x30f31c,0x30f870,0x30fcbc,0x3101bc,0x310408};
 for(unsigned i=0;i<8;++i){ps2::st32(EO+32+i*4,init[i]);ps2::st32(EO+432+i*4,equipment_inputs[i]);}
 ps2::st32(EO+28,8);c.r[29].w[0]=EO;equipment_hook_003105EC(c);
 c.r[4].w[0]=EO;c.r[29].w[0]=EO-16;equipment_hook_0013CC38(c);ps2::st32(EO+1032,1);flush();
 check(co.owner()==Owner::equipment&&!desktop_input::keyboard_navigation().active(409,transport.environment()),"equipment source entry inherited navigation");
 auto equipment_draw=[&](){c.r[5].w[0]=EO;c.r[29].w[0]=EO-64;c.r[31].w[0]=0x13cd50;equipment_hook_0030DAFC(c);
  ps2::st32(EO-96+24,0x13cd50);c.r[17].w[0]=EO;equipment_hook_0030DC90(c);};
 // A successful native draw owns keys even when queued projection falls back.
 equipment_draw();clock_at(410);co.on_frame_submitted(ram,410,false);ack(410);flush();
 check(desktop_input::keyboard_navigation().active(410,transport.environment()),"equipment completed draw ACK missing");
 check(!transport.click(410,10000,10000,false).owned,"equipment invented pointer surface");
 // Real equipment widget call site 2c2178 -> original selector11e830. Native
 // confirm/cancel results come from the original shared consumer, never stubs.
 mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+SELECTOR);
 ps2::st8(EW+32768+18688,1); // original widget permits its active selector
 for(unsigned button:{0x2000u,0x4000u}){
  ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[17].w[0]=EW;c.r[29].w[0]=EO-512;
  equipment_selector_native(c,0,0);
  check(c.r[2].w[0]==(button==0x2000?1u:2u),"equipment original selector action failed");
  check(ps2::ld32(0xadea30)==button,"equipment adapter rewrote pad state");
 }
 ps2::st32(0xadea30,0);
 for(unsigned f=411;f<531;++f){clock_at(f);flush();check(desktop_input::keyboard_navigation().active(f,transport.environment()),"equipment held navigation oscillated");}
 // Unknown child framework owns input until its real return; identical parent
 // RAM is not a new birth and cannot restore the previous admitted ACK.
 c.r[4].w[0]=0x1600000;c.r[29].w[0]=EO-1024;equipment_hook_0013CC38(c);flush();
 check(co.owner()!=Owner::equipment&&!desktop_input::keyboard_navigation().active(530,transport.environment()),"equipment leaked into unknown nested modal");
 c.r[16].w[0]=0x1600000;c.r[29].w[0]=EO-1072;equipment_hook_0013CD68(c);flush();
 check(!desktop_input::keyboard_navigation().active(530,transport.environment()),"equipment parent resume invented ACK");
 equipment_draw();submit(531);ack(531);flush();
 check(desktop_input::keyboard_navigation().active(531,transport.environment()),"equipment resumed source ACK missing");
 transport.publish_environment({true,false,false,12});flush();
 check(!desktop_input::keyboard_navigation().active(531,transport.environment()),"equipment focus loss kept keys");
 transport.publish_environment({true,true,false,12});flush();
 check(!desktop_input::keyboard_navigation().active(531,transport.environment()),"equipment focus regain invented ACK");
 equipment_draw();submit(532);ack(532);flush();
 ps2::st32(EO+432,0);flush();check(!desktop_input::keyboard_navigation().active(532,transport.environment()),"equipment callback mutation kept permit");
 ps2::st32(EO+432,equipment_inputs[0]);flush();check(!desktop_input::keyboard_navigation().active(532,transport.environment()),"restored callback resurrected ACK");
 equipment_draw();submit(533);ack(533);flush();
 c.r[16].w[0]=EO;c.r[29].w[0]=EO-64;equipment_hook_0013CD68(c);flush();
 check(!desktop_input::keyboard_navigation().active(533,transport.environment()),"equipment original framework return kept permit");
 c.r[29].w[0]=EO;equipment_hook_00310604(c);
 // Status ID8 owns its exact allocation; both aspect modes are keyboard-only.
 for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,wide?14u:13u});flush();
 constexpr unsigned SO=ES-87152,SW=SO+21200,ST=SO+86148;
 c={};c.r[29].w[0]=ES;c.r[31].w[0]=0x2bf3c4;equipment_hook_002C3D34(c);
 std::fill(ram.begin()+SO,ram.begin()+ES,0);ps2::st32(ES-16,0x2bf3c4);ps2::st32(SO+8,SO);
 ps2::st32(SO+12,0x2c24d8);ps2::st32(SO+16,0x2c2714);ps2::st32(SO+20,0x2c2730);ps2::st32(SO+24,0x2c2784);
 constexpr unsigned si[]={0x2c2afc,0x2c2d98,0x2c3240,0x2c369c,0x2c39fc},su[]={0x2c2c30,0x2c31a0,0x2c3580,0x2c3894,0x2c3be0};
 for(unsigned i=0;i<5;++i){ps2::st32(SO+32+i*4,si[i]);ps2::st32(SO+432+i*4,su[i]);}
 ps2::st32(SO+28,5);c.r[29].w[0]=SO;equipment_hook_002C3D98(c);
 c.r[4].w[0]=SO;c.r[29].w[0]=SO;equipment_hook_0013CC38(c);ps2::st32(SO+1032,1);flush();
 check(co.owner()==Owner::status&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status inherited navigation");
 auto status_draw=[&](){c.r[5].w[0]=SO;c.r[29].w[0]=SO-48;c.r[31].w[0]=0x13cd50;equipment_hook_002C2784(c);
  ps2::st32(SO-112+40,0x13cd50);c.r[18].w[0]=SO;equipment_hook_002C2A5C(c);};
 auto status_ack=[&](){auto f=ps2::frame_count()+1;status_draw();clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 status_ack();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status source draw ACK missing");
 check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"status invented pointer surface");
 transport.publish_environment({true,false,wide,wide?14u:13u});flush();
 check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status focus loss kept lease");
 transport.publish_environment({true,true,wide,wide?14u:13u});flush();
 check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status focus regain invented ACK");status_ack();
 status_draw();submit(ps2::frame_count()+1);ack(ps2::frame_count(),false);flush();
 check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed status Present revoked the still-visible lease");status_ack();
 // Exact Status horizontal tab consumer, actual left/right/cancel native pad bits.
 for(unsigned button:{0x80u,0x20u,0x4000u}){
  ps2::st32(ST,1|2|4|8);ps2::st32(ST+4,3);ps2::st32(ST+8,1);ps2::st32(0xadea30,button);
  c={};c.budget=1000000;c.r[4].w[0]=ST;c.r[29].w[0]=SO-512;c.r[31].w[0]=0x765432;
  status_tabs_native(c,0,0);
  check(c.pc==0x765432&&c.r[2].w[0]==(button==0x4000?2u:4u),"status actual tab consumer result");
  check(ps2::ld32(ST+8)==(button==0x80?0u:button==0x20?2u:1u),"status actual tab index");
  check(ps2::ld32(0xadea30)==button,"status rewrote native input");
 }
 ps2::st32(0xadea30,0);
 for(unsigned i=0;i<120;++i){clock_at(ps2::frame_count()+1);flush();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status held lease expired");}
 c.r[4].w[0]=0x1600000;c.r[29].w[0]=SO-1024;equipment_hook_0013CC38(c);flush();
 check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status unknown modal inherited lease");
 c.r[16].w[0]=0x1600000;c.r[29].w[0]=SO-1072;equipment_hook_0013CD68(c);flush();
 check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status modal return invented ACK");status_ack();
 ps2::st32(SO+432,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status mutated callback kept lease");
 ps2::st32(SO+432,su[0]);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status restored callback invented ACK");status_ack();
 c.r[16].w[0]=SO;c.r[29].w[0]=SO-48;equipment_hook_0013CD68(c);flush();
 check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"status framework exit kept lease");
 c.r[29].w[0]=SO;equipment_hook_002C3E24(c);
 (void)SW;
 }
 // Save has its own source loop, not the submenu framework. Phase2 only.
 for(unsigned mode:{3u,2u})for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,wide?16u:15u});flush();
 constexpr unsigned GP=0xb00000,SAVE=0xd178c0;
 const unsigned LOOP=ES-(mode==2?64:48), caller=mode==2?0x2bf34c:0x2bf33c;
 auto begin_slots=[&](){if(mode==2)equipment_hook_0030C3E0(c);else equipment_hook_0030C4E8(c);};
 c={};c.r[29].w[0]=ES;c.r[31].w[0]=0x765432;c.r[28].w[0]=GP;begin_slots();flush();
 check(co.owner()!=Owner::save_slots,"wrong Save caller acquired ownership");
 c.r[29].w[0]=ES;c.r[31].w[0]=caller;begin_slots();
 std::fill(ram.begin()+SAVE,ram.begin()+SAVE+63104,0);ps2::st32(GP-20544,SAVE);
 ps2::st32(ES-(mode==2?16:8),caller);ps2::st32(LOOP+24,mode==2?0x30c438:0x30c548);
 ps2::st16(SAVE+63078,mode);ps2::st16(SAVE+63076,2);
 // Cross-mode wrapper return and wrong stack cannot authenticate the loop.
 ps2::st32(LOOP+24,mode==2?0x30c548:0x30c438);
 c.r[29].w[0]=LOOP;equipment_hook_0030C0F0(c);flush();
 check(co.owner()!=Owner::save_slots,"cross-mode loop caller acquired owner");
 ps2::st32(LOOP+24,mode==2?0x30c438:0x30c548);
 c.r[29].w[0]=LOOP-16;equipment_hook_0030C0F0(c);flush();
 check(co.owner()!=Owner::save_slots,"wrong slot loop stack acquired owner");
 c.r[29].w[0]=LOOP;equipment_hook_0030C0F0(c);flush();
 check(co.owner()==Owner::save_slots&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save inherited keyboard");
 auto save_draw=[&](){c.r[29].w[0]=LOOP;c.r[28].w[0]=GP;c.r[18].w[0]=0xade9c0;equipment_hook_0030C314(c);equipment_hook_0030C334(c);};
 auto save_ack=[&](){save_draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 save_ack();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save slot ACK missing");
 check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Save invented pointer geometry");
 ps2::st32(GP-20544,SAVE+16);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"mutated Save singleton kept lease");
 ps2::st32(GP-20544,SAVE);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"restored Save singleton reused ACK");save_ack();
 c.r[4].w[0]=0x1600000;c.r[29].w[0]=ES-1024;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save leaked to unknown modal");
 c.r[16].w[0]=0x1600000;c.r[29].w[0]=ES-1072;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save unknown modal return invented ACK");save_ack();
 save_draw();submit(ps2::frame_count()+1);ack(ps2::frame_count(),false);flush();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed Save Present revoked the still-visible lease");save_ack();
 // Original 12-slot native input handler, including real busy getter/setter.
 // Confirm returns a native result only; no save writer or filesystem is invoked.
 for(unsigned occupied:{0u,1u})for(unsigned selected=0;selected<12;++selected)for(unsigned button:{0x10u,0x40u,0x2000u,0x4000u}){
  ps2::st8(0xc3f958+selected*48,occupied);ps2::st8(0xc3f959+selected*48,0);
  ps2::st16(SAVE+63090,selected);ps2::st16(SAVE+63078,mode);ps2::st16(SAVE+63076,2);ps2::st16(SAVE+63040,0);
  ps2::st32(0xadea30,button);ps2::st16(0xadea40,0);ps2::st16(0xadea44,0);
  c={};c.r[28].w[0]=GP;c.r[29].w[0]=ES-1024;c.r[31].w[0]=0x765432;c.budget=1000000;
  save_slots_native(c,0,0);
  unsigned expected=button==0x10?(selected+11)%12:button==0x40?(selected+1)%12:selected;
  check(c.pc==0x765432&&ps2::ld16(SAVE+63090)==expected,"Save original slot selection");
  check(c.r[2].w[0]==(button==0x2000?(mode==3||occupied?1u:0u):button==0x4000?2u:0u),"Save original confirm/cancel result");
  check(ps2::ld32(0xadea30)==button,"Save rewrote native pad");
 }
 ps2::st32(0xadea30,0);
 for(unsigned i=0;i<120;++i){clock_at(ps2::frame_count()+1);flush();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save held keyboard expired");}
 for(unsigned phase:{0u,1u,3u,5u,14u,65535u}){
  ps2::st16(SAVE+63076,phase);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save unknown phase inherited lease");
  ps2::st16(SAVE+63076,2);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save return invented ACK");save_ack();
 }
 // Only Save phase10/message17 admits its initialized two-choice overwrite popup.
 {constexpr unsigned W=SAVE+308;
  auto popup=[&](){mf::fixture();std::copy(ram.begin()+mf::N,ram.begin()+mf::N+1080,ram.begin()+W);
   ps2::st32(W,0x417c30);ps2::st32(W+12,2);ps2::st32(W+16,1);ps2::st32(W+24,SAVE+1388);
   c={};c.budget=1000000;c.r[4].w[0]=W+28;c.r[29].w[0]=ES-1024;c.r[31].w[0]=0x765432;popup_initialize(c,0,0);
   c.r[4].w[0]=W;popup_activate(c,0,0);ps2::st8(W+1070,128);
   for(unsigned row=0;row<2;++row){ps2::st16(SAVE+1388+row*8,3);ps2::st16(SAVE+1390+row*8,3);ps2::st32(SAVE+1392+row*8,0xa80000-26056+row*8);}
   ps2::st16(SAVE+63076,10);ps2::st16(SAVE+63080,17);};
  popup();flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"overwrite inherited slot ACK");
  save_ack();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment())==(mode==3),"overwrite mode/ACK gate");
  if(mode==3){
   for(unsigned selection:{0u,1u})for(unsigned button:{0u,0x10u,0x40u,0x2000u,0x4000u}){
    popup();ps2::st16(W+1058,selection);ps2::st32(0xadea28,button);ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[4].w[0]=W;c.r[29].w[0]=ES-1024;c.r[31].w[0]=0x765432;
    save_overwrite_popup(c,0,0);check(c.pc==0x765432&&c.r[2].w[0]==(button==0?5u:(button==0x10||button==0x40)?4u:(button==0x4000||selection==1)?2u:1u),"overwrite original popup result");
    check(ps2::ld32(0xadea30)==button,"overwrite rewrote pad");
    if(button==0x10||button==0x40)check(ps2::ld16(W+1058)==1-selection,"overwrite original vertical navigation");
   }
   ps2::st32(0xadea28,0);ps2::st32(0xadea30,0);popup();save_ack();
   for(unsigned offset:{63080u,320u,324u,332u,1360u,1362u,1372u,1378u,1388u,1392u,1400u}){
    unsigned original=ps2::ld32(SAVE+offset);ps2::st32(SAVE+offset,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"overwrite malformed source retained lease");
    ps2::st32(SAVE+offset,original);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"overwrite repair reused ACK");save_ack();
   }
   save_draw();ps2::st16(SAVE+63076,2);auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"overwrite stale phase draw ACK accepted");
  }
  ps2::st16(SAVE+63076,2);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"slot inherited overwrite ACK");save_ack();
 }
 ps2::st16(SAVE+63078,mode==2?3:2);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Load borrowed Save lease");ps2::st16(SAVE+63078,mode);save_ack();
 transport.publish_environment({true,false,wide,wide?16u:15u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save focus loss kept lease");
 transport.publish_environment({true,true,wide,wide?16u:15u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save focus regain invented ACK");save_ack();
 c.r[29].w[0]=LOOP;equipment_hook_0030C34C(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Save native loop exit kept lease");
 c.r[29].w[0]=ES-(mode==2?32:16);if(mode==2)equipment_hook_0030C4D4(c);else equipment_hook_0030C578(c);flush();
 }
 // Main ID9: only its phase0 root, never its recursive child framework.
 for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,wide?20u:19u});flush();
 constexpr unsigned ENTRY=ES-16,O=ENTRY-32704,W=O+1524;
 c={};c.r[4].w[0]=0;c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2c6d64;ps2::st32(ENTRY,0);equipment_hook_002C6C6C(c);flush();
 check(co.owner()!=Owner::cards,"indexed menu unknown wrapper acquired owner");
 ps2::st32(ENTRY,0x2bf3d4);c.r[29].w[0]=ENTRY;equipment_hook_002C6C6C(c);
 std::fill(ram.begin()+O,ram.begin()+ENTRY,0);ps2::st32(ENTRY-16,0x2c6d64);
 ps2::st32(O+8,O);ps2::st32(O+12,0x2c63d0);ps2::st32(O+16,0x2c64d8);ps2::st32(O+24,0x2c6500);ps2::st32(O+28,5);
 constexpr unsigned ini[]={0x2c65c0,0x2c66e4,0x2c68c4,0x2c69fc,0x2c6b34};
 constexpr unsigned inp[]={0x2c666c,0x2c67a0,0x2c6974,0x2c6aac,0x2c6be4};
 for(unsigned i=0;i<5;++i){ps2::st32(O+32+i*4,ini[i]);ps2::st32(O+432+i*4,inp[i]);}
 c.r[29].w[0]=O;equipment_hook_002C6CBC(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=O;c.r[31].w[0]=0x2c6d40;equipment_hook_0013CC38(c);ps2::st32(O+1032,1);flush();
 check(co.owner()==Owner::cards&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"indexed root inherited keyboard");
 unsigned cards_frame=O;
 auto indexed_draw=[&](){c.r[5].w[0]=O;c.r[29].w[0]=cards_frame-48;c.r[31].w[0]=0x13cd50;equipment_hook_002C6500(c);
  ps2::st32(cards_frame-80+16,0x13cd50);c.r[16].w[0]=O;c.r[17].w[0]=0xade9c0;equipment_hook_002C65AC(c);};
 auto indexed_ack=[&](){indexed_draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 indexed_ack();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"indexed root source ACK missing");
 check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"indexed root invented pointer geometry");
 // Original phase handler -> popup -> native selector. No recursive confirm branch is invoked.
 for(unsigned button:{0u,0x10u,0x40u,0x4000u}){
  mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+W+28);
  ps2::st32(W+1076,0x3f800000);ps2::st16(W+1052,4);ps2::st16(W+1054,1);ps2::st16(W+1064,0x5700);ps2::st16(W+1058,1);ps2::st32(0xadea30,button);
  c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;indexed_root_native(c,0,0);
  check(c.pc==0x765432&&c.r[2].sw[0]==(button==0x4000?1:-1),"indexed root original cancel/result");
  check(ps2::ld16(W+1058)==(button==0x10?0u:button==0x40?2u:1u),"indexed original root navigation");
  check(ps2::ld32(0xadea30)==button,"indexed root rewrote pad");
 }
 ps2::st32(0xadea30,0);
 for(unsigned phase:{1u,2u,3u,4u,65535u}){ps2::st16(O,phase);flush();check(co.owner()==Owner::none,"indexed recursive phase admitted");ps2::st16(O,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"indexed root phase return reused ACK");indexed_ack();}
 // Authenticate only the exact root callback's nested phase1..4 frame.
 for(unsigned phase=1;phase<=4;++phase){
  c.r[4].w[0]=O;c.r[5].w[0]=phase;c.r[31].w[0]=0x765432;c.r[29].w[0]=O-80;equipment_hook_0013CC38(c);
  ps2::st16(O,phase);ps2::st32(O+1032,2);ps2::st32(O-64,0x13cd18);ps2::st32(O-96,0x2c66b0);cards_frame=O-80;
  indexed_ack();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards forged child caller admitted");
  c.r[16].w[0]=O;c.r[29].w[0]=O-128;equipment_hook_0013CD68(c);ps2::st16(O,0);ps2::st32(O+1032,1);cards_frame=O;indexed_ack();
  c.r[4].w[0]=O;c.r[5].w[0]=phase;c.r[31].w[0]=0x2c66b0;c.r[29].w[0]=O-80;equipment_hook_0013CC38(c);
  ps2::st16(O,phase);ps2::st32(O+1032,2);ps2::st32(O-64,0x13cd18);ps2::st32(O-96,0x2c66b0);cards_frame=O-80;flush();
  check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards child inherited parent ACK");indexed_ack();
  check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards exact child ACK rejected");
  ps2::st16(O,phase==4?1:phase+1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards child stage mismatch admitted");ps2::st16(O,phase);indexed_ack();
  ps2::st32(O-64,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards mutated parent return admitted");ps2::st32(O-64,0x13cd18);indexed_ack();
  // Full original stage cancel -> original list selector -> original hide/fade helpers.
  constexpr unsigned G=O+4048;mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+G+58);
  ps2::st32(G+12,1);ps2::st32(G+2144,0);ps2::st16(G+1092,0);ps2::st32(0xadea30,0x4000);
  c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;
  switch(phase){case 1:cards_child_1(c,0,0);break;case 2:cards_child_2(c,0,0);break;case 3:cards_child_3(c,0,0);break;case 4:cards_child_4(c,0,0);break;}
  check(c.pc==0x765432&&c.r[2].w[0]==1,"Cards original child cancel failed");
  check(ps2::ld16(G+2174)==2&&ps2::ld16(G+2172)==1,"Cards original child hide missing");check(ps2::ld32(0xadea30)==0x4000,"Cards child rewrote pad");ps2::st32(0xadea30,0);
  c.r[16].w[0]=O;c.r[29].w[0]=O-128;equipment_hook_0013CD68(c);ps2::st16(O,0);ps2::st32(O+1032,1);cards_frame=O;flush();
  check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards child exit leaked ACK");indexed_ack();
 }
 ps2::st32(O+32672,1);flush();check(co.owner()==Owner::none,"indexed alternate entry admitted");ps2::st32(O+32672,0);indexed_ack();
 c.r[4].w[0]=O;c.r[29].w[0]=O-1024;equipment_hook_0013CC38(c);ps2::st32(O+1032,2);flush();
 check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"recursive framework inherited root ACK");
 indexed_ack();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"recursive same-object frame acquired fresh root ACK");
 c.r[16].w[0]=O;c.r[29].w[0]=O-1072;equipment_hook_0013CD68(c);ps2::st32(O+1032,1);flush();
 check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"recursive return invented root ACK");indexed_ack();
 indexed_draw();submit(ps2::frame_count()+1);ack(ps2::frame_count(),false);flush();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed indexed Present revoked the still-visible lease");indexed_ack();
 ps2::st32(O+432,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"indexed callback drift retained lease");ps2::st32(O+432,inp[0]);indexed_ack();
 c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002C6D48(c);flush();
 check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"indexed source teardown retained lease");
 }
 // Formation: bounded native root and its three exact recursive stages.
 for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,wide?24u:23u});flush();
 constexpr unsigned O=ES-89984;
 c={};c.r[29].w[0]=ES;c.r[31].w[0]=0x765432;equipment_hook_002C8AA0(c);flush();check(co.owner()!=Owner::formation,"Formation foreign entry admitted");
 c.r[29].w[0]=ES;c.r[31].w[0]=0x2bf3e4;equipment_hook_002C8AA0(c);
 std::fill(ram.begin()+O,ram.begin()+ES,0);ps2::st32(ES-16,0x2bf3e4);
 ps2::st32(O+8,O);ps2::st32(O+12,0x2c81e4);ps2::st32(O+16,0x2c82b0);ps2::st32(O+24,0x2c82d8);ps2::st32(O+28,4);
 constexpr unsigned ini[]={0x2c842c,0x2c866c,0x2c87f8,0x2c8910},inp[]={0x2c8468,0x2c86c0,0x2c8848,0x2c8a0c},callers[]={0,0x2c85e0,0x2c8610,0x2c8638};
 for(unsigned i=0;i<4;++i){ps2::st32(O+32+i*4,ini[i]);ps2::st32(O+432+i*4,inp[i]);}
 c.r[29].w[0]=O;equipment_hook_002C8B00(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=O;c.r[31].w[0]=0x2c8b6c;equipment_hook_0013CC38(c);ps2::st32(O+1032,1);flush();
 check(co.owner()==Owner::formation&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation inherited ACK");
 unsigned frame=O;
 auto draw=[&](){c.r[5].w[0]=O;c.r[29].w[0]=frame-48;c.r[31].w[0]=0x13cd50;equipment_hook_002C82D8(c);ps2::st32(frame-64,0x13cd50);c.r[16].w[0]=O;equipment_hook_002C8380(c);};
 auto present=[&](){draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation root ACK missing");
 check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Formation invented pointer");
 for(unsigned phase=0;phase<4;++phase){
  if(phase){
   ps2::st16(O,phase);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation unscoped child admitted");
   c.r[4].w[0]=O;c.r[5].w[0]=phase;c.r[31].w[0]=0x765432;c.r[29].w[0]=O-96;equipment_hook_0013CC38(c);ps2::st32(O+1032,2);ps2::st32(O-56,0x13cd18);ps2::st32(O-112,callers[phase]);frame=O-96;present();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation forged child caller admitted");
   c.r[16].w[0]=O;c.r[29].w[0]=O-144;equipment_hook_0013CD68(c);ps2::st32(O+1032,1);frame=O;
   c.r[4].w[0]=O;c.r[5].w[0]=phase;c.r[31].w[0]=callers[phase];c.r[29].w[0]=O-96;equipment_hook_0013CC38(c);ps2::st32(O+1032,2);ps2::st32(O-56,0x13cd18);ps2::st32(O-112,callers[phase]);frame=O-96;
   flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation child inherited ACK");present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation child ACK missing");
   ps2::st32(O-56,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation bad return admitted");ps2::st32(O-56,0x13cd18);present();
   ps2::st16(O,phase==3?1:phase+1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation wrong phase admitted");ps2::st16(O,phase);present();
  }
  // Exact original input wrappers, without party mutation/preview/game-data handlers.
  for(unsigned button:{0u,0x2000u,0x4000u}){
   constexpr unsigned widgets[]={1632,10480,51456,80080}, offsets[]={2420,3480,1740,282};
   const auto W=O+widgets[phase],S=W+offsets[phase];mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+S);
   if(phase==3){ps2::st32(W+224+12,1);ps2::st32(W+224+2144,0);ps2::st16(W+224+1092,0);}
   ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[4].w[0]=W;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;
   if(phase==0){c.r[17].w[0]=W;c.r[15].d[0]=ps2::ld64(W+3456);ps2::st64(O-512+16,0x765432);formation_root_selector(c,0,0);}else if(phase==1)formation_party_selector(c,0,0);else if(phase==2)formation_support_selector(c,0,0);else formation_list_selector(c,0,0);
   check(c.pc==0x765432&&c.r[2].w[0]==(button==0x2000?1u:button==0x4000?2u:5u),"Formation original selector result");check(ps2::ld32(0xadea30)==button,"Formation rewrote pad");
  }
  ps2::st32(0xadea30,0);
  if(phase){c.r[16].w[0]=O;c.r[29].w[0]=O-144;equipment_hook_0013CD68(c);ps2::st16(O,0);ps2::st32(O+1032,1);frame=O;flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation child exit retained ACK");present();}
 }
 for(unsigned phase:{4u,65535u}){ps2::st16(O,phase);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation unknown phase admitted");ps2::st16(O,0);present();}
 draw();auto failed=ps2::frame_count()+1;clock_at(failed);co.on_frame_submitted(ram,failed,false);ack(failed,false);flush();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed Formation Present revoked the still-visible lease");present();
 transport.publish_environment({true,false,wide,wide?24u:23u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation focus loss retained ACK");transport.publish_environment({true,true,wide,wide?24u:23u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation focus regain invented ACK");present();
 ps2::st32(O+432,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation callback drift admitted");ps2::st32(O+432,inp[0]);present();
 c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002C8B74(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Formation exit retained ACK");
 }
 // Song Magic main wrapper only, never the targeted alternate wrapper.
 for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,wide?26u:25u});flush();
 constexpr unsigned O=ES-15520,F=O-16;
 c={};c.r[29].w[0]=ES;c.r[31].w[0]=0x765432;equipment_hook_002CADA8(c);flush();check(co.owner()!=Owner::song_magic,"Song foreign entry admitted");
 c.r[29].w[0]=ES;c.r[31].w[0]=0x2bf3b4;equipment_hook_002CADA8(c);
 std::fill(ram.begin()+O,ram.begin()+ES,0);ps2::st32(ES-16,0x2bf3b4);ps2::st32(O-8,0x2cadc0);ps2::st32(O+15488,0xffffffff);
 ps2::st32(O+8,O);ps2::st32(O+12,0x2ca6f8);ps2::st32(O+16,0x2ca7a8);ps2::st32(O+24,0x2ca7ec);ps2::st32(O+28,1);ps2::st32(O+32,0x2ca980);ps2::st32(O+432,0x2caaa0);
 c.r[29].w[0]=F;c.r[16].w[0]=O;equipment_hook_002CAD84(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=F;c.r[31].w[0]=0x2cad90;equipment_hook_0013CC38(c);ps2::st32(O+1032,1);flush();
 check(co.owner()==Owner::song_magic&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song inherited ACK");
 auto draw=[&](){c.r[5].w[0]=O;c.r[29].w[0]=F-48;c.r[31].w[0]=0x13cd50;equipment_hook_002CA7EC(c);ps2::st32(F-64,0x13cd50);c.r[17].w[0]=O;equipment_hook_002CA870(c);};
 auto present=[&](){draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song source ACK missing");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Song invented pointer");
 for(unsigned mode:{0u,1u,7u}){ps2::st32(O+15488,mode);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song alternate targeted mode admitted");ps2::st32(O+15488,0xffffffff);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song mode return reused ACK");present();}
 for(unsigned phase:{1u,65535u}){ps2::st16(O,phase);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song unknown stage admitted");ps2::st16(O,0);present();}
 for(bool list:{false,true})for(unsigned button:{0u,0x2000u,0x4000u}){
  const auto W=O+(list?2800:1632),S=W+(list?282:0);mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+S);
  if(list){ps2::st32(W+236,1);ps2::st32(W+2368,0);ps2::st16(W+1316,0);}
  ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[4].w[0]=W;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;
  if(list)formation_list_selector(c,0,0);else song_tabs_selector(c,0,0);
  check(c.pc==0x765432&&c.r[2].w[0]==(button==0x2000?1u:button==0x4000?2u:5u),"Song original input result");check(ps2::ld32(0xadea30)==button,"Song rewrote pad");
 }
 ps2::st32(0xadea30,0);
 c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=O-1024;c.r[31].w[0]=0x2cad90;equipment_hook_0013CC38(c);ps2::st32(O+1032,2);flush();present();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song unknown nested frame admitted");
 c.r[16].w[0]=O;c.r[29].w[0]=O-1072;equipment_hook_0013CD68(c);ps2::st32(O+1032,1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song parent return inherited ACK");present();
 transport.publish_environment({true,false,wide,wide?26u:25u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song focus loss retained ACK");transport.publish_environment({true,true,wide,wide?26u:25u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song focus return inherited ACK");present();
 ps2::st32(O+432,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song callback drift admitted");ps2::st32(O+432,0x2caaa0);present();
 draw();auto fail=ps2::frame_count()+1;clock_at(fail);co.on_frame_submitted(ram,fail,false);ack(fail,false);flush();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed Song Present revoked the still-visible lease");present();
 c.r[16].w[0]=O;c.r[29].w[0]=F-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002CADC0(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Song exit retained ACK");
 }
 // Help heap owner, tied to original allocation/dispatch rather than RAM shape.
 for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,wide?28u:27u});flush();
 constexpr unsigned O=0x1600000,F=ES-16;
 c={};c.r[29].w[0]=ES;c.r[31].w[0]=0x765432;equipment_hook_002CD268(c);c.r[29].w[0]=F;c.r[31].w[0]=0x2cd280;c.r[2].w[0]=O;ps2::st32(F+8,0x2bf404);equipment_hook_002CD280(c);flush();check(co.owner()!=Owner::help,"Help allocation without source entry admitted");
 c.r[29].w[0]=ES;c.r[31].w[0]=0x2bf404;equipment_hook_002CD268(c);flush();check(co.owner()==Owner::none,"Help pending allocation exposed main owner");c.r[29].w[0]=F;c.r[31].w[0]=0x2cd280;c.r[2].w[0]=O;ps2::st32(F+8,0x2bf404);equipment_hook_002CD280(c);
 std::fill(ram.begin()+O,ram.begin()+O+9840,0);ps2::st32(O+8,O);ps2::st32(O+12,0x2ccad0);ps2::st32(O+16,0x2ccbec);ps2::st32(O+20,0x2ccc00);ps2::st32(O+24,0x2ccc08);ps2::st32(O+28,2);ps2::st32(O+32,0x2cce10);ps2::st32(O+36,0x2ccf7c);ps2::st32(O+432,0x2ccecc);ps2::st32(O+436,0x2cd160);
 c.r[29].w[0]=F;c.r[16].w[0]=O;equipment_hook_002CD2FC(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=F;c.r[31].w[0]=0x2cd308;equipment_hook_0013CC38(c);ps2::st32(O+1032,1);flush();check(co.owner()==Owner::help&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help inherited ACK");
 unsigned frame=F;
 auto draw=[&](){c.r[5].w[0]=O;c.r[29].w[0]=frame-48;c.r[31].w[0]=0x13cd50;equipment_hook_002CCC08(c);ps2::st32(frame-64,0x13cd50);c.r[16].w[0]=O;equipment_hook_002CCDFC(c);};
 auto present=[&](){draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help root ACK missing");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Help invented pointer");
 for(unsigned button:{0u,0x4000u}){mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+O+7552);ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=F-512;c.r[31].w[0]=0x765432;help_root_native(c,0,0);check(c.pc==0x765432&&c.r[2].sw[0]==(button?1:-1),"Help original root cancel");check(ps2::ld32(0xadea30)==button,"Help rewrote pad");}
 ps2::st32(0xadea30,0);ps2::st16(O,1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help unscoped child admitted");
 c.r[4].w[0]=O;c.r[5].w[0]=1;c.r[29].w[0]=F-64;c.r[31].w[0]=0x2ccf34;equipment_hook_0013CC38(c);ps2::st32(O+1032,2);ps2::st32(F-56,0x13cd18);ps2::st32(F-80,0x2ccf34);frame=F-64;flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help child inherited ACK");present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help child ACK missing");
 ps2::st32(F-56,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help forged parent return admitted");ps2::st32(F-56,0x13cd18);present();
 // Original entire child cancel: list selector, page selector, native hide/fade.
 mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+O+1690);std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+O+8620);ps2::st32(O+1644,1);ps2::st32(O+3776,0);ps2::st16(O+2724,0);ps2::st16(O+9814,ps2::ld16(O+2720));ps2::st32(0xadea30,0x4000);
 c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=F-512;c.r[31].w[0]=0x765432;help_child_native(c,0,0);check(c.pc==0x765432&&c.r[2].w[0]==0,"Help original child cancel");check(ps2::ld16(O+3806)==2&&ps2::ld16(O+3804)==1,"Help original child hide missing");ps2::st32(0xadea30,0);
 c.r[16].w[0]=O;c.r[29].w[0]=F-112;equipment_hook_0013CD68(c);ps2::st16(O,0);ps2::st32(O+1032,1);frame=F;flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help parent return inherited ACK");present();
 for(unsigned phase:{1u,2u,65535u}){ps2::st16(O,phase);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help wrong root phase admitted");ps2::st16(O,0);present();}
 transport.publish_environment({true,false,wide,wide?28u:27u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help focus loss retained ACK");transport.publish_environment({true,true,wide,wide?28u:27u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help focus regain inherited ACK");present();
 c.r[16].w[0]=O;c.r[29].w[0]=F-48;equipment_hook_0013CD68(c);c.r[16].w[0]=O;c.r[29].w[0]=F;equipment_hook_002CD308(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Help free retained ACK");
 }
 // Install: source main entry and exact recursive browsing stages 0..4.
 for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,wide?30u:29u});flush();constexpr unsigned O=ES-171248;
 c={};c.r[29].w[0]=ES;c.r[31].w[0]=0x765432;equipment_hook_00312400(c);flush();check(co.owner()!=Owner::install,"Install foreign entry admitted");c.r[29].w[0]=ES;c.r[31].w[0]=0x2bf468;equipment_hook_00312400(c);
 std::fill(ram.begin()+O,ram.begin()+ES,0);ps2::st32(ES-16,0x2bf468);ps2::st32(O+8,O);ps2::st32(O+12,0x310754);ps2::st32(O+16,0x3109f8);ps2::st32(O+20,0x310a70);ps2::st32(O+24,0x310a8c);ps2::st32(O+28,6);
 constexpr unsigned ini[]={0x310cc4,0x311290,0x31164c,0x311a08,0x311fe0,0x312138},inp[]={0x310e6c,0x3113c4,0x3116f8,0x311c18,0x3120a4,0x312290};for(unsigned i=0;i<6;++i){ps2::st32(O+32+i*4,ini[i]);ps2::st32(O+432+i*4,inp[i]);}
 c.r[29].w[0]=O;equipment_hook_0031246C(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=O;c.r[31].w[0]=0x312478;equipment_hook_0013CC38(c);ps2::st32(O+1032,1);flush();check(co.owner()==Owner::install&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install inherited ACK");
 constexpr unsigned offsets[]={0,80,176,272,384},returns[]={0,0x311170,0x3114ec,0x3118a8,0x311e58},saved[]={0,16,32,32,48};unsigned frame=O;
 auto draw=[&](){c.r[5].w[0]=O;c.r[29].w[0]=frame-48;c.r[31].w[0]=0x13cd50;equipment_hook_00310A8C(c);ps2::st32(frame-64,0x13cd50);c.r[17].w[0]=O;equipment_hook_00310BB0(c);};
 auto present=[&](){draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install root ACK missing");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Install invented pointer");
 for(unsigned phase=0;phase<5;++phase){
  if(phase){frame=O-offsets[phase];c.r[4].w[0]=O;c.r[5].w[0]=phase;c.r[29].w[0]=frame;c.r[31].w[0]=returns[phase];equipment_hook_0013CC38(c);ps2::st16(O,phase);ps2::st32(O+1032,phase+1);ps2::st32(frame+saved[phase],0x13cd18);ps2::st32(frame-16,returns[phase]);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install child inherited ACK");present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install child ACK missing");ps2::st32(frame+saved[phase],0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install bad parent return admitted");ps2::st32(frame+saved[phase],0x13cd18);present();}
  for(unsigned button:{0u,0x2000u,0x4000u}){
   constexpr unsigned widgets[]={130256,134016,146144,146144,168940};unsigned W=O+widgets[phase],offset=(phase==0||phase==4)?28:phase==1?282:74;mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+W+offset);
   if(phase>0 && phase<4){unsigned G=W+(phase==1?224:16);ps2::st32(G+12,1);ps2::st32(G+2144,0);ps2::st16(G+1092,0);}
   ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[4].w[0]=W;c.r[29].w[0]=O-1024;c.r[31].w[0]=0x765432;
   if(phase==4){c.r[17].w[0]=O;install_confirmation_call(c,0,0);}else if(!phase)shop_root_widget(c,0,0);else if(phase==1)formation_list_selector(c,0,0);else install_recipe_list(c,0,0);
   check(c.pc==(phase==4?0x3120ccu:0x765432u)&&c.r[2].w[0]==(button==0x2000?1u:button==0x4000?2u:5u),"Install original list result");check(ps2::ld32(0xadea30)==button,"Install rewrote pad");
   if(phase==2){W=O+143888;mf::fixture();for(unsigned s:{104u,1146u})std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+W+s);ps2::st64(W+2248,1ull<<32);c={};c.budget=1000000;c.r[4].w[0]=W;c.r[29].w[0]=O-1024;c.r[31].w[0]=0x765432;install_slot_selector(c,0,0);check(c.pc==0x765432&&c.r[2].w[0]==(button==0x2000?1u:button==0x4000?2u:5u),"Install original slot result");}
   if(phase==3){W=O+170048;mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+W+104);c={};c.budget=1000000;c.r[4].w[0]=W;c.r[29].w[0]=O-1024;c.r[31].w[0]=0x765432;install_number_selector(c,0,0);check(c.pc==0x765432&&c.r[2].w[0]==ps2::ld16(W+1148),"Install original numeric selection/cache");}
  }
  ps2::st32(0xadea30,0);
 }
 // Phase 4 must not inherit a different recursion depth; targeted phase 5 stays closed.
 for(unsigned phase:{3u,5u,65535u}){ps2::st16(O,phase);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install unsupported stage admitted");ps2::st16(O,4);present();}
 ps2::st32(O+171224,512);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install alternate mode admitted");ps2::st32(O+171224,0);present();
 for(unsigned phase=4;phase;--phase){c.r[16].w[0]=O;c.r[29].w[0]=O-offsets[phase]-48;equipment_hook_0013CD68(c);ps2::st16(O,phase-1);ps2::st32(O+1032,phase);frame=O-offsets[phase-1];flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install parent return inherited ACK");present();}
 transport.publish_environment({true,false,wide,wide?30u:29u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install focus loss retained ACK");transport.publish_environment({true,true,wide,wide?30u:29u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install focus regain inherited ACK");present();
 c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_00312480(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Install exit retained ACK");
 }
 // Shop is entered by a different native framework, never by main-menu ID.
 c.r[29].w[0]=mf::N;hook_002BF6AC(c);c.r[29].w[0]=mf::N;hook_002BF6CC(c);
 // Real title initializer constructs a variable two-to-four-row action map.
 // Stop at the selector result, before dispatch can start/load a game.
 {constexpr unsigned TO=0x1700000,W=TO+1348,SP=TO-512;
  for(unsigned load:{0u,1u})for(unsigned bonus:{0u,1u}){
   const unsigned count=2+load+bonus;
   for(unsigned selected=0;selected<count;++selected)for(unsigned button:{0u,0x10u,0x40u,0x2000u,0x4000u}){
    std::fill(ram.begin()+TO,ram.begin()+TO+2464,0);ps2::st8(0xa70000+29196,load);ps2::st8(0xc40000-1769,bonus);
    c={};c.budget=1000000;c.r[4].w[0]=W;c.r[29].w[0]=SP;c.r[31].w[0]=0x765432;popup_initialize(c,0,0);
    c.r[4].w[0]=TO;title_stage_initialize(c,0,0);c.r[4].w[0]=TO;title_choices_initialize(c,0,0);
    check(c.pc==0x765432&&ps2::ld32(TO+2408)==count,"title native count");
    unsigned index=0;check(ps2::ld32(TO+2392+4*index++)==0,"title New Game map");
    if(load)check(ps2::ld32(TO+2392+4*index++)==1,"title Load map");
    if(bonus)check(ps2::ld32(TO+2392+4*index++)==2,"title bonus map");
    check(ps2::ld32(TO+2392+4*index)==3,"title Options map");
    check(ps2::ld16(W+1024)==count&&ps2::ld16(W+1026)==1,"title native vertical geometry");
    ps2::st16(W+1030,selected);ps2::st32(0xadea28,button);ps2::st32(0xadea30,button);
    c={};c.budget=1000000;c.r[16].w[0]=TO;c.r[29].w[0]=SP;title_selector_call(c,0,0);
    const auto expected=button==0x10?(selected+count-1)%count:button==0x40?(selected+1)%count:selected;
    check(c.pc==0x2d3c0c&&ps2::ld16(W+1030)==expected,"title original selector movement");
    check(c.r[2].w[0]==((button==0||button==0x4000)?5u:button==0x2000?1u:4u),"title native selector result");
   }
  }
  ps2::st32(0xadea28,0);ps2::st32(0xadea30,0);ps2::st8(0xa70000+29196,0);ps2::st8(0xc40000-1769,0);
 }
 // Original Extra menu initializer and selector only; never dispatch any child.
 {constexpr unsigned O=0x1700000,P=O+1452,W=P+28,SP=O-512;
  for(unsigned selected=0;selected<7;++selected)for(unsigned button:{0u,0x10u,0x40u,0x2000u,0x4000u}){
   std::fill(ram.begin()+O,ram.begin()+O+2608,0);
   c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=SP;c.r[31].w[0]=0x765432;extra_initialize(c,0,0);
   check(c.pc==0x765432&&c.r[29].w[0]==SP,"Extra native initializer stack");
   check(ps2::ld32(P)==0x895e30&&ps2::ld32(P+12)==7&&ps2::ld32(P+16)==1&&ps2::ld32(P+24)==O+2532,"Extra native popup layout");
   check(ps2::ld16(W+1024)==7&&ps2::ld16(W+1026)==1,"Extra seven vertical rows");
   for(unsigned i=0;i<7;++i){check(ps2::ld16(O+2532+8*i)==3&&ps2::ld16(O+2534+8*i)==3,"Extra enabled cell");check(ps2::ld32(O+2536+8*i)==ps2::ld32(0xa39948+4*i),"Extra original label mapping");}
   check(ps2::ld32(P+4)==34&&ps2::ld32(P+8)==50,"Extra native popup position");
   ps2::st16(W+1030,selected);ps2::st32(P+1076,0x3f800000);ps2::st32(0xadea28,button);ps2::st32(0xadea30,button);
   c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=SP;extra_selector_call(c,0,0);
   const auto expected=button==0x10?(selected+6)%7:button==0x40?(selected+1)%7:selected;
   check(c.pc==0x2d42b4&&ps2::ld16(W+1030)==expected,"Extra original selector movement");
   check(c.r[2].w[0]==(button==0?5u:button==0x2000?1u:button==0x4000?2u:4u),"Extra original selector result");
  }
  ps2::st32(0xadea28,0);ps2::st32(0xadea30,0);
 }
 // Music Hall original availability compaction, all 99 indices and mixed lists.
 {constexpr unsigned O=0x1600000,G=O+1040,FLAGS=0xc3f8a8,TABLE=0x8963d0;
  for(unsigned pattern=0;pattern<102;++pattern){
   std::fill(ram.begin()+O,ram.begin()+O+4768,0);std::fill(ram.begin()+FLAGS,ram.begin()+FLAGS+99,0);
   std::vector<unsigned> expected;
   for(unsigned i=0;i<99;++i){const bool on=pattern<99?i==pattern:pattern==99?false:pattern==100?true:i%3==1;if(on){ram[FLAGS+i]=i%2?255:1;expected.push_back(i);}}
   const auto before=std::vector<unsigned char>(ram.begin()+FLAGS,ram.begin()+FLAGS+99);
   c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_hall_map(c,0,0);
   check(c.pc==0x765431&&ps2::ld32(O+4740)==expected.size()&&c.r[6].w[0]==expected.size(),"music original availability count");
   check(std::equal(before.begin(),before.end(),ram.begin()+FLAGS),"music mapping modified unlock flags");
   for(unsigned row=0;row<expected.size();++row){const auto id=expected[row];check(ps2::ld16(O+4540+row*2)==id,"music original compact index");check(ps2::ld16(O+3328+row*8)==0&&ps2::ld16(O+3330+row*8)==3&&ps2::ld32(O+3332+row*8)==ps2::ld32(TABLE+id*16),"music original label record");}
   if(expected.empty())continue;
   // Actual original update/selector. Audio endpoint is capture-only, not playback.
   for(unsigned row=0;row<expected.size();++row)for(unsigned button:{0u,0x10u,0x40u,0x2000u,0x4000u}){
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_list_initialize(c,0,0);check(c.pc==0x765429,"music list initializer boundary");ps2::st32(G+12,7);ps2::st32(G+24,expected.size());c.r[4].w[0]=G;music_selector_activate(c,0,0);check(c.pc==0x765430,"music native selector activation boundary");
    ps2::st32(G+2144,0);ps2::st16(G+1092,0);ps2::st16(G+1088,row);ps2::st16(G+58+1024,expected.size());ps2::st16(G+58+1026,1);ps2::st16(G+58+1030,row);ps2::st32(0xadea30,button);ps2::st32(0xadea28,button);music_command=-1;
    c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_hall_update(c,0,0);
    check(c.pc==0x765432&&c.r[2].sw[0]==(button==0x4000?1:-1),"music original update result");
    check(ps2::ld16(G+1088)<expected.size(),"music navigation escaped list");if(button==0x10&&row>0)check(ps2::ld16(G+1088)==row-1,"music Up step");if(button==0x40&&row+1<expected.size())check(ps2::ld16(G+1088)==row+1,"music Down step");
    const auto track=static_cast<int>(ps2::ld32(TABLE+expected[row]*16+4));if(music_command!=(button==0x2000&&track>=0?track:-1))std::cerr<<"music mismatch pattern="<<pattern<<" row="<<row<<" button="<<button<<" selected="<<ps2::ld16(G+1088)<<" expected="<<track<<" command="<<music_command<<"\n";check(music_command==(button==0x2000&&track>=0?track:-1),"music original playback command mapping");
   }
  }
  ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);
 }
 // Movie Theater always retains the first movie, even with no unlock flags.
 {constexpr unsigned O=0x1600000,G=O+1040,FLAGS=0xc3f887,TABLE=0x896a00;
  for(unsigned pattern=0;pattern<26;++pattern){
   std::fill(ram.begin()+O,ram.begin()+O+4000,0);std::fill(ram.begin()+FLAGS,ram.begin()+FLAGS+23,0);std::vector<unsigned> rows;
   for(unsigned i=0;i<23;++i){bool on=pattern<23?i==pattern:pattern==23?false:pattern==24?true:i%3==1;if(on)ram[FLAGS+i]=i%2?255:1;if(on||i==0)rows.push_back(i);}
   const auto flags=std::vector<unsigned char>(ram.begin()+FLAGS,ram.begin()+FLAGS+23);
   c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;movie_theater_map(c,0,0);check(c.pc==0x765431&&ps2::ld32(O+3976)==rows.size(),"Movie original compact count");
   for(unsigned row=0;row<rows.size();++row){const auto i=rows[row];check(ps2::ld16(O+3928+2*row)==i&&ps2::ld16(O+3328+8*row)==0&&ps2::ld16(O+3330+8*row)==3&&ps2::ld32(O+3332+8*row)==ps2::ld32(TABLE+16*i),"Movie original compact row");}
   for(unsigned row=0;row<rows.size();++row)for(unsigned button:{0u,0x10u,0x40u,0x2000u,0x4000u}){
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_list_initialize(c,0,0);
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[5].w[0]=7;c.r[6].w[0]=rows.size();c.r[7].w[0]=1;c.r[8].w[0]=O+3328;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_constructor(c,0,0);check(c.pc==0x765428&&ps2::ld32(G)==0x434ca0&&ps2::ld32(G+12)==10&&ps2::ld32(G+36)==O+3328,"Movie real list constructor");
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_selector_activate(c,0,0);check(c.pc==0x765430,"Movie selector activation boundary");
    ps2::st32(G+2144,0);ps2::st16(G+1092,0);ps2::st16(G+1088,row);ps2::st16(G+58+1030,row);ps2::st32(0xadea30,button);ps2::st32(0xadea28,button);movie_calls.clear();
    c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;movie_capture=true;movie_theater_update(c,0,0);movie_capture=false;check(c.pc==0x765432&&c.r[2].sw[0]==(button==0x4000?1:-1),"Movie original handler return");
    check(ps2::ld16(G+1088)<rows.size(),"Movie selector bounds");if(button==0x10&&row)check(ps2::ld16(G+1088)==row-1,"Movie Up");if(button==0x40&&row+1<rows.size())check(ps2::ld16(G+1088)==row+1,"Movie Down");
    std::vector<std::pair<unsigned,int>> expected;const auto t=TABLE+16*rows[row];const int movie=ps2::ld32(t+4),music=ps2::ld32(t+8),resource=ps2::ld32(t+12);
    if(button==0x2000&&movie>=0){if(resource>=0)expected.emplace_back(0x146a30,resource);if(music>=0){expected.emplace_back(0x148e20,0);expected.emplace_back(0x148b84,music);expected.emplace_back(0x14c8e8,movie);if(resource>=0)expected.emplace_back(0x146bec,resource);expected.emplace_back(0x1491fc,30);}else{expected.emplace_back(0x14c8bc,movie);if(resource>=0)expected.emplace_back(0x146bec,resource);}}
    if(movie_calls!=expected){std::cerr<<"movie pattern="<<pattern<<" row="<<row<<" button="<<button<<" actual:";for(auto [pc,id]:movie_calls)std::cerr<<" "<<std::hex<<pc<<":"<<std::dec<<id;std::cerr<<" expected:";for(auto [pc,id]:expected)std::cerr<<" "<<std::hex<<pc<<":"<<std::dec<<id;std::cerr<<"\n";}check(movie_calls==expected,"Movie original command sequence (not row ordinal)");check(std::equal(flags.begin(),flags.end(),ram.begin()+FLAGS),"Movie changed unlock flags");
   }
  }
  ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);movie_calls.clear();
 }
 // Source-bound title lifetime and complete draw, independent of pointer aspect.
 for(bool wide:{false,true}) {
  transport.publish_environment({true,true,wide,wide?36u:35u});flush();
  constexpr unsigned TO=0x1700000,ENTRY=TO+2464,W=TO+1348,UPDATE=TO-80;
  std::fill(ram.begin()+TO-256,ram.begin()+TO+2464,0);
  auto enter=[&](unsigned caller){c={};c.r[29].w[0]=ENTRY;c.r[31].w[0]=caller;equipment_hook_002D3DB0(c);};
  enter(0x765432);flush();check(co.owner()!=Owner::title,"title accepted unrelated caller");enter(0x14377c);
  constexpr unsigned callbacks[]={0x2d333c,0x2d3448,0,0x2d3504},ini[]={0x2d379c,0x2d3834,0x2d3940,0x2d3a00},update[]={0x2d37f4,0x2d3868,0x2d395c,0x2d3bec};
  ps2::st32(TO+8,TO);ps2::st32(TO+28,4);ps2::st32(TO+2448,0x14377c);
  for(unsigned i=0;i<4;++i){ps2::st32(TO+12+i*4,callbacks[i]);ps2::st32(TO+32+i*4,ini[i]);ps2::st32(TO+432+i*4,update[i]);}
  c.r[29].w[0]=TO;equipment_hook_002D3E54(c);
  c.r[4].w[0]=TO;c.r[5].w[0]=0;c.r[29].w[0]=TO;c.r[31].w[0]=0x2d3e60;equipment_hook_0013CC38(c);
  ps2::st32(TO-16,0x2d3e60);ps2::st16(TO,3);ps2::st16(TO+2,3);ps2::st32(TO+1032,1);
  ps2::st8(0xa7720c,1);ps2::st8(0xc3f917,1);
  c={};c.budget=1000000;c.r[4].w[0]=W;c.r[29].w[0]=TO-1024;c.r[31].w[0]=0x765432;popup_initialize(c,0,0);
  c.r[4].w[0]=TO;title_stage_initialize(c,0,0);c.r[4].w[0]=TO;title_choices_initialize(c,0,0);flush();
  check(co.owner()==Owner::title&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title acquired keys without ACK");
  auto begin=[&](){c={};c.r[4].w[0]=0xade9c0;c.r[5].w[0]=TO;c.r[29].w[0]=TO-48;c.r[31].w[0]=0x13cd50;equipment_hook_002D3504(c);};
  auto end=[&](){c.r[16].w[0]=TO;c.r[29].w[0]=TO-80;ps2::st32(TO-64,0x13cd50);equipment_hook_002D358C(c);};
  auto submit=[&](){auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
  auto present=[&](){begin();end();submit();};
  begin();submit();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title partial draw accepted");
  present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title complete ACK missing");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"title invented pointer");
  // Supply the original type-0 endpoint at the controlled renderer boundary,
  // then use the actual submitted geometry and retail selector callback.
  auto paint_label=[&](unsigned row,bool start) {
   constexpr unsigned leaf=TO-8192;
   const auto record=start?0x42d830u:0x42d8f0u+row*144;
   for(auto [offset,value]:std::initializer_list<std::pair<unsigned,unsigned>>{
       {40,record},{48,0x114a70},{80,0x118b90},{2312,0x1163f4},{2352,0x11907c},
       {2368,0x11e4e8},{2400,0x11e430},{2432,start?0x2d3580u:0x2d358cu}}) ps2::st32(leaf+offset,value);
   ps2::screen_source::Draw draw{};draw.count=2;
   draw.vertices[0].x=(1728+240)*16;draw.vertices[1].x=(1728+400)*16;
   draw.vertices[0].y=(1824+280+row*30)*16;draw.vertices[1].y=draw.vertices[0].y+24*16;
   ps2::Cpu source{};source.r[29].w[0]=leaf;
   const auto sprite=ps2::ld32(record)+20*ps2::ld16(record+8);
   ps2::at1_widescreen::session().screen_draw(source,sprite,0,draw);
  };
  auto shown_title=[&](bool start) {
   begin();for(unsigned i=0;i<(start?1:ps2::ld32(TO+2408));++i)paint_label(i,start);
   end();
   const auto f=ps2::frame_count()+1;
   ::submit(f);ack(f);flush();return f;
  };
  shown_title(false);
  // A software renderer can keep more source frames in flight than the
  // coordinator keeps snapshots. Only the image actually presented may act.
  for (int i=0;i<26;++i) {
   begin();for(unsigned row=0;row<4;++row)paint_label(row,false);end();
   ::submit(ps2::frame_count()+1);
  }
  const auto tf=ps2::frame_count();
  check(ack(tf-20),"late display receipt missed after saturating source snapshots");flush();
  check(transport.click(tf,0,0,false).generation,"late title roster did not publish a surface");
  transport.shown_scene(0,tf-19);
  check(co.on_frame_presented(tf-19,true,true,0,{}),"display without geometry was not retired");flush();
  check(!transport.click(tf,32768,49000,false).generation,"missing visual proof inherited the old title buttons");
  check(ack(tf-18),"subsequent real title picture did not recover");flush();
  check(fixture_visible_geometry && fixture_visible_geometry->count==4,"title did not present the row roster");
  const auto hit_y=[&](unsigned row) {const auto r=fixture_visible_geometry->bounds[row];return int((r.top+r.bottom)/2);};
  auto read_title_selector=[&](){
   c={};c.budget=1000000;c.r[16].w[0]=TO;c.r[29].w[0]=UPDATE;ps2::st32(UPDATE+16,0x13cd18);
   title_selector_call(c,0,0);return c.r[2].w[0];
  };
  transport.hover_window(tf,32768,hit_y(2),{0,0,65536,65536},transport.environment().viewport_revision);
  check(read_title_selector()==5 && ps2::ld16(W+1030)==2,"title hover did not transfer the original highlight");
  transport.click(tf,32768,hit_y(3),false);
  check(read_title_selector()==1 && ps2::ld16(W+1030)==3,"direct title click did not select and confirm Options");
  check(read_title_selector()==5,"title click activated twice");
  ps2::st16(TO,1);ps2::st16(TO+2,1);ps2::st32(TO+1048,0x42d830);
  const auto sf=shown_title(true);
  check(fixture_visible_geometry && fixture_visible_geometry->count==1,"Press Start label missing");
  check(!transport.click(sf,50,50,false).buttons,"Press Start activated outside caption");
  check(transport.click(sf,32768,hit_y(0),false).buttons==0x2000,"Press Start caption did not deliver Circle");
  ps2::st16(TO,3);ps2::st16(TO+2,3);present();
  for(unsigned offset:{0u,8u,24u,28u,432u,1032u,2372u,2374u,2384u,2392u,2408u,2448u}) {
   const auto old=ps2::ld32(TO+offset);ps2::st32(TO+offset,old^(offset==2384?256u:1u));flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title source drift kept lease");ps2::st32(TO+offset,old);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title repaired fields reused ACK");present();
  }
  ps2::st32(TO+2416,1800);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title timeout retained lease");ps2::st32(TO+2416,0);present();
  ps2::st8(0xc3f917,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title availability drift retained lease");
  c={};c.budget=1000000;c.r[4].w[0]=TO;c.r[29].w[0]=TO-1024;c.r[31].w[0]=0x765432;title_choices_initialize(c,0,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title changed map reused ACK");present();
  // Selecting a child revokes before dispatch, including children without a framework.
  c={};c.r[16].w[0]=TO;c.r[17].w[0]=1;c.r[29].w[0]=UPDATE;ps2::st32(UPDATE+16,0x13cd18);equipment_hook_002D3C18(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title child inherited keys");
  begin();end();submit();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title child obtained parent draw");
  c.r[16].w[0]=TO;c.r[29].w[0]=UPDATE;ps2::st32(UPDATE+16,0x13cd18);equipment_hook_002D3D9C(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title child return reused ACK");present();
  c.r[4].w[0]=0x1600000;c.r[5].w[0]=0;c.r[29].w[0]=TO-1024;c.r[31].w[0]=0x765432;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title nested framework inherited keys");c.r[16].w[0]=0x1600000;c.r[29].w[0]=TO-1072;equipment_hook_0013CD68(c);present();
  // Enter the exact Extra child; its lease is separate from suspended Title.
  ps2::st8(0xc3f917,1);c={};c.budget=1000000;c.r[4].w[0]=TO;c.r[29].w[0]=TO-1024;c.r[31].w[0]=0x765432;title_choices_initialize(c,0,0);
  ps2::st16(TO+2378,2); // Load is available in this fixture: New, Load, Extra, Options.
  c={};c.r[16].w[0]=TO;c.r[17].w[0]=1;c.r[29].w[0]=UPDATE;ps2::st32(UPDATE+16,0x13cd18);equipment_hook_002D3C18(c);
  constexpr unsigned E=UPDATE-2608;
  std::fill(ram.begin()+E-128,ram.begin()+E+2608,0);
  c={};c.r[29].w[0]=UPDATE;c.r[31].w[0]=0x765432;equipment_hook_002D438C(c);flush();check(co.owner()!=Owner::title_extra,"Extra unrelated caller");
  c.r[29].w[0]=UPDATE;c.r[31].w[0]=0x2d3d0c;equipment_hook_002D438C(c);
  ps2::st32(E+2592,0x2d3d0c);ps2::st32(E+8,E);ps2::st32(E+28,1);ps2::st32(E+1032,1);
  constexpr unsigned ec[]={0x2d40d4,0x2d4144,0,0x2d4168};for(unsigned i=0;i<4;++i)ps2::st32(E+12+4*i,ec[i]);
  ps2::st32(E+32,0x2d41c8);ps2::st32(E+432,0x2d429c);
  c={};c.r[29].w[0]=E;equipment_hook_002D43E8(c);
  c.r[4].w[0]=E;c.r[5].w[0]=0;c.r[29].w[0]=E;c.r[31].w[0]=0x2d43f4;equipment_hook_0013CC38(c);ps2::st32(E-16,0x2d43f4);
  c={};c.budget=1000000;c.r[4].w[0]=E;c.r[29].w[0]=E-512;c.r[31].w[0]=0x765432;extra_initialize(c,0,0);flush();
  check(co.owner()==Owner::title_extra&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra missing source owner or premature lease");
  auto eb=[&](){c={};c.r[5].w[0]=E;c.r[29].w[0]=E-48;c.r[31].w[0]=0x13cd50;equipment_hook_002D4168(c);};
  auto ee=[&](){c.r[16].w[0]=E+1452;c.r[29].w[0]=E-80;ps2::st32(E-64,0x13cd50);equipment_hook_002D41B4(c);};
  auto ep=[&](){eb();ee();submit();};
  eb();submit();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra partial draw");ep();
  check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra complete ACK missing");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Extra invented pointer");
  {
   unsigned delivered=0;
   ps2::defer_ram_write(unrelated,1,[&](std::uint8_t *out){*out=0x61;++delivered;});
   co.frame_boundary(ps2::guest_source_ram());
   check(!delivered&&co.owner()==Owner::title_extra,"Extra identity observed unrelated guest pixels");
   const auto caller=ps2::ld32(E+2592);
   ps2::defer_ram_write(E+2592,4,[&](std::uint8_t *out){std::memcpy(out,&caller,4);++delivered;});
   co.frame_boundary(ps2::guest_source_ram());
   check(delivered==2&&co.owner()==Owner::title_extra,"Extra identity skipped its overlapping caller write");
  }
  // The common popup draw leaves its inclusive native template measurement
  // at SP. Drive its real epilogue and the original Extra selector caller.
  {
   constexpr unsigned popup=E+1452, sp=E-176;
   eb();ps2::st8(popup+1070,128);ps2::st32(popup+1076,0x3f800000);
   ps2::st16(sp,0);ps2::st16(sp+2,0);
   ps2::st16(sp+4,ps2::ld32(0x895e30+16));ps2::st16(sp+6,ps2::ld32(0x895e30+20));
   ps2::st32(sp+88,0x2d41b4);c.r[16].w[0]=popup;c.r[17].w[0]=7;c.r[29].w[0]=sp;
   common_draw(c);ee();auto f=ps2::frame_count()+1;::submit(f);ack(f);flush();
   check(fixture_visible_geometry&&fixture_visible_geometry->count==7,"Extra complete popup rectangle roster");
   const auto center=[&](unsigned i) {const auto &r=fixture_visible_geometry->bounds[i];return std::pair{int((r.left+r.right)/2),int((r.top+r.bottom)/2)};};
   const auto select_extra=[&] {
       c={};c.budget=1000000;c.r[4].w[0]=E;c.r[29].w[0]=E-48;c.r[31].w[0]=0x13cd18;extra_selector_call(c,0,0);
       return c.r[2].w[0];
   };
   const auto [x,y]=center(6);
   transport.hover_window(f,x,y,{0,0,65536,65536},transport.environment().viewport_revision);
   check(select_extra()==5&&ps2::ld16(popup+1058)==6,"hover did not focus Music Hall without opening it");
   const auto [x2,y2]=center(1);transport.click(f,x2,y2,false);
   check(select_extra()==1&&ps2::ld16(popup+1058)==1,"Extra click did not select the pointed viewer");
   ps2::st16(popup+1058,0);ep();
  }
  for(unsigned off:{0u,8u,12u,28u,32u,432u,1032u,1452u,1464u,1468u,1476u,2504u,2508u,2516u,2532u,2536u,2592u}){
   const auto old=ps2::ld32(E+off);ps2::st32(E+off,old^(off==2516?256u:1u));flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra source drift retained lease");ps2::st32(E+off,old);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra restored field inherited ACK");ep();
  }
  ps2::st16(TO+2378,3);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra wrong parent action");ps2::st16(TO+2378,2);ep();
  // Unknown nested frameworks cannot inherit the Extra root lease.
  c={};c.r[4].w[0]=E-1024;c.r[5].w[0]=0;c.r[29].w[0]=E-1024;c.r[31].w[0]=0x765432;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra unknown nested framework");c.r[16].w[0]=E-1024;c.r[29].w[0]=E-1072;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra nested return inherited ACK");ep();
  // A fully valid but changed Title availability map also requires a fresh ACK.
  ps2::st8(0xa7720c,0);c={};c.budget=1000000;c.r[4].w[0]=TO;c.r[29].w[0]=E-2048;c.r[31].w[0]=0x765432;title_choices_initialize(c,0,0);ps2::st16(TO+2378,1);flush();check(co.owner()==Owner::title_extra&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra changed parent map reused ACK");ep();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra map without Load rejected");
  ps2::st8(0xa7720c,1);c={};c.budget=1000000;c.r[4].w[0]=TO;c.r[29].w[0]=E-2048;c.r[31].w[0]=0x765432;title_choices_initialize(c,0,0);ps2::st16(TO+2378,2);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra restored parent map reused ACK");ep();
  c={};c.r[16].w[0]=E;c.r[29].w[0]=E-64;c.r[2].w[0]=1;ps2::st32(E-56,0x13cd18);equipment_hook_002D42B4(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra child inherited lease");ep();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra child obtained parent draw");
  // Exact Extra -> Cards mode1 wrapper; existing mode0 path above is unchanged.
  {constexpr unsigned ENTRY=E-80,O=ENTRY-32704,W=O+1524;
   ps2::st16(E+2510,0);ps2::st32(ENTRY,0x2d42fc);ps2::st32(ENTRY+24,0x13cd18);
   c={};c.r[4].w[0]=1;c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2c6d64;equipment_hook_002C6C6C(c);flush();check(co.owner()!=Owner::cards,"Extra Cards borrowed in-game caller");
   c.r[4].w[0]=0;c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2c6d80;equipment_hook_002C6C6C(c);flush();check(co.owner()!=Owner::cards,"Extra Cards borrowed mode0");
   c.r[4].w[0]=1;c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2c6d80;equipment_hook_002C6C6C(c);
 std::fill(ram.begin()+O,ram.begin()+ENTRY,0);ps2::st32(ENTRY-16,0x2c6d80);ps2::st32(O+32672,1);
 ps2::st32(O+8,O);ps2::st32(O+12,0x2c63d0);ps2::st32(O+16,0x2c64d8);ps2::st32(O+24,0x2c6500);ps2::st32(O+28,5);
 constexpr unsigned ini[]={0x2c65c0,0x2c66e4,0x2c68c4,0x2c69fc,0x2c6b34};
 constexpr unsigned inp[]={0x2c666c,0x2c67a0,0x2c6974,0x2c6aac,0x2c6be4};
 for(unsigned i=0;i<5;++i){ps2::st32(O+32+i*4,ini[i]);ps2::st32(O+432+i*4,inp[i]);}
 c.r[29].w[0]=O;equipment_hook_002C6CBC(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=O;c.r[31].w[0]=0x2c6d40;equipment_hook_0013CC38(c);ps2::st32(O+1032,1);flush();
 check(co.owner()==Owner::cards&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"indexed root inherited keyboard");
 unsigned cards_frame=O;
 auto indexed_draw=[&](){c.r[5].w[0]=O;c.r[29].w[0]=cards_frame-48;c.r[31].w[0]=0x13cd50;equipment_hook_002C6500(c);
  ps2::st32(cards_frame-80+16,0x13cd50);c.r[16].w[0]=O;c.r[17].w[0]=0xade9c0;equipment_hook_002C65AC(c);};
 auto indexed_ack=[&](){indexed_draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 indexed_ack();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"indexed root source ACK missing");
 check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"indexed root invented pointer geometry");
 // Original phase handler -> popup -> native selector. No recursive confirm branch is invoked.
 for(unsigned button:{0u,0x10u,0x40u,0x4000u}){
  mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+W+28);
  ps2::st32(W+1076,0x3f800000);ps2::st16(W+1052,4);ps2::st16(W+1054,1);ps2::st16(W+1064,0x5700);ps2::st16(W+1058,1);ps2::st32(0xadea30,button);
  c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;indexed_root_native(c,0,0);
  check(c.pc==0x765432&&c.r[2].sw[0]==(button==0x4000?1:-1),"indexed root original cancel/result");
  check(ps2::ld16(W+1058)==(button==0x10?0u:button==0x40?2u:1u),"indexed original root navigation");
  check(ps2::ld32(0xadea30)==button,"indexed root rewrote pad");
 }
 ps2::st32(0xadea30,0);
 for(unsigned phase:{1u,2u,3u,4u,65535u}){ps2::st16(O,phase);flush();check(co.owner()==Owner::none,"indexed recursive phase admitted");ps2::st16(O,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"indexed root phase return reused ACK");indexed_ack();}
 // Authenticate only the exact root callback's nested phase1..4 frame.
 for(unsigned phase=1;phase<=4;++phase){
  c.r[4].w[0]=O;c.r[5].w[0]=phase;c.r[31].w[0]=0x765432;c.r[29].w[0]=O-80;equipment_hook_0013CC38(c);
  ps2::st16(O,phase);ps2::st32(O+1032,2);ps2::st32(O-64,0x13cd18);ps2::st32(O-96,0x2c66b0);cards_frame=O-80;
  indexed_ack();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards forged child caller admitted");
  c.r[16].w[0]=O;c.r[29].w[0]=O-128;equipment_hook_0013CD68(c);ps2::st16(O,0);ps2::st32(O+1032,1);cards_frame=O;indexed_ack();
  c.r[4].w[0]=O;c.r[5].w[0]=phase;c.r[31].w[0]=0x2c66b0;c.r[29].w[0]=O-80;equipment_hook_0013CC38(c);
  ps2::st16(O,phase);ps2::st32(O+1032,2);ps2::st32(O-64,0x13cd18);ps2::st32(O-96,0x2c66b0);cards_frame=O-80;flush();
  check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards child inherited parent ACK");indexed_ack();
  check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards exact child ACK rejected");
  ps2::st16(O,phase==4?1:phase+1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards child stage mismatch admitted");ps2::st16(O,phase);indexed_ack();
  ps2::st32(O-64,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards mutated parent return admitted");ps2::st32(O-64,0x13cd18);indexed_ack();
  // Full original stage cancel -> original list selector -> original hide/fade helpers.
  constexpr unsigned G=O+4048;mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+G+58);
  ps2::st32(G+12,1);ps2::st32(G+2144,0);ps2::st16(G+1092,0);ps2::st32(0xadea30,0x4000);
  c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;
  switch(phase){case 1:cards_child_1(c,0,0);break;case 2:cards_child_2(c,0,0);break;case 3:cards_child_3(c,0,0);break;case 4:cards_child_4(c,0,0);break;}
  check(c.pc==0x765432&&c.r[2].w[0]==1,"Cards original child cancel failed");
  check(ps2::ld16(G+2174)==2&&ps2::ld16(G+2172)==1,"Cards original child hide missing");check(ps2::ld32(0xadea30)==0x4000,"Cards child rewrote pad");ps2::st32(0xadea30,0);
  c.r[16].w[0]=O;c.r[29].w[0]=O-128;equipment_hook_0013CD68(c);ps2::st16(O,0);ps2::st32(O+1032,1);cards_frame=O;flush();
  check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Cards child exit leaked ACK");indexed_ack();
 }
   ps2::st8(0xa7720c,0);c={};c.budget=1000000;c.r[4].w[0]=TO;c.r[29].w[0]=O-2048;c.r[31].w[0]=0x765432;title_choices_initialize(c,0,0);ps2::st16(TO+2378,1);flush();check(co.owner()==Owner::cards&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra Cards changed Title map reused ACK");indexed_ack();
   ps2::st8(0xa7720c,1);c={};c.budget=1000000;c.r[4].w[0]=TO;c.r[29].w[0]=O-2048;c.r[31].w[0]=0x765432;title_choices_initialize(c,0,0);ps2::st16(TO+2378,2);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra Cards restored Title map reused ACK");indexed_ack();
   ps2::st16(E+2510,1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra Cards wrong parent row");ps2::st16(E+2510,0);indexed_ack();
   ps2::st32(ENTRY,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra Cards forged parent caller");ps2::st32(ENTRY,0x2d42fc);indexed_ack();
   ps2::st32(O+32672,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra Cards mode changed");ps2::st32(O+32672,1);indexed_ack();
   c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002C6D48(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra Cards exit leaked lease");
  }
  c.r[16].w[0]=E;c.r[29].w[0]=E-64;ps2::st32(E-56,0x13cd18);equipment_hook_002D4378(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra child return inherited ACK");ep();
  // A separate exact Extra row6 lifetime, never borrowed from Cards or Title.
  {constexpr unsigned ENTRY=E-64,O=ENTRY-4768,G=O+1040;
   ps2::st16(E+2510,6);c={};c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;c.r[2].w[0]=1;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D42B4(c);
   std::fill(ram.begin()+O-128,ram.begin()+O+4768,0);
   c={};c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d3d0c;equipment_hook_002D6BDC(c);flush();check(co.owner()!=Owner::music_hall,"Music forged origin");
   c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d435c;equipment_hook_002D6BDC(c);
   ps2::st32(O+4752,0x2d435c);ps2::st32(O+8,O);ps2::st32(O+28,1);ps2::st32(O+1032,1);
   constexpr unsigned mc[]={0x2d68e0,0x2d6978,0,0x2d699c};for(unsigned i=0;i<4;++i)ps2::st32(O+12+4*i,mc[i]);ps2::st32(O+32,0x2d6a04);ps2::st32(O+432,0x2d6b54);
   c={};c.r[29].w[0]=O;equipment_hook_002D6C40(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=O;c.r[31].w[0]=0x2d6c4c;equipment_hook_0013CC38(c);ps2::st32(O-16,0x2d6c4c);
   auto init_music=[&](){
    c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_hall_map(c,0,0);
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_list_initialize(c,0,0);
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[5].w[0]=7;c.r[6].w[0]=ps2::ld32(O+4740);c.r[7].w[0]=1;c.r[8].w[0]=O+3328;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_constructor(c,0,0);check(c.pc==0x765428&&ps2::ld32(G)==0x434ca0&&ps2::ld32(G+12)==10&&ps2::ld32(G+28)==1&&ps2::ld32(G+36)==O+3328,"Music original label pointer constructor");
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_selector_activate(c,0,0);
    ps2::st32(G+2144,0);ps2::st16(G+1092,0);ps2::st16(G+1088,0);ps2::st16(G+58+1024,ps2::ld32(O+4740));ps2::st16(G+58+1026,1);ps2::st16(G+58+1030,0);
    c={};c.r[16].w[0]=O;c.r[29].w[0]=O-64;ps2::st32(O-56,0x13cca4);equipment_hook_002D6B44(c);flush();
   };
   std::fill(ram.begin()+0xc3f8a8,ram.begin()+0xc3f8a8+99,0);for(unsigned i:{0u,12u,98u})ram[0xc3f8a8+i]=1;init_music();
   check(co.owner()==Owner::music_hall&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music missing owner or early lease");
   auto mb=[&](){c={};c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;equipment_hook_002D699C(c);};
   auto me=[&](){c.r[16].w[0]=G;c.r[29].w[0]=O-80;ps2::st32(O-64,0x13cd50);equipment_hook_002D69F0(c);};
   auto mp=[&](){mb();me();submit();};
   mb();submit();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music partial draw");mp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music complete ACK");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Music invented mouse");
   for(unsigned off:{0u,8u,12u,28u,32u,432u,1032u,1040u,1052u,1068u,1076u,3328u,3332u,4540u,4740u,4752u}){
    const auto old=ps2::ld32(O+off);ps2::st32(O+off,old^1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music source drift retained lease");ps2::st32(O+off,old);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music repair reused ACK");mp();
   }
   const auto track=ps2::ld32(0x8963d4);ps2::st32(0x8963d4,track+1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music changed track retained ACK");ps2::st32(0x8963d4,track);mp();
   // Same-count availability replacement cannot reuse an earlier immutable map.
   ram[0xc3f8a8]=0;ram[0xc3f8a9]=1;flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music same-count unlock drift");init_music();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music reinit inherited ACK");mp();
   for(unsigned row=0;row<3;++row)for(unsigned button:{0u,0x10u,0x40u,0x2000u,0x4000u}){
    init_music();ps2::st16(G+1088,row);ps2::st16(G+58+1030,row);mp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music action missing ACK");
    ps2::st32(0xadea30,button);ps2::st32(0xadea28,button);music_command=-1;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_hall_update(c,0,0);
    const auto id=ps2::ld16(O+4540+2*row);check(c.pc==0x765432&&c.r[2].sw[0]==(button==0x4000?1:-1),"Music actual update return");check(music_command==(button==0x2000?int(ps2::ld32(0x8963d4+16*id)):-1),"Music actual command track ID");
   }
   ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);init_music();mp();
   c={};c.r[4].w[0]=O-1024;c.r[5].w[0]=0;c.r[29].w[0]=O-1024;c.r[31].w[0]=0x765432;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music unknown nested child");c.r[16].w[0]=O-1024;c.r[29].w[0]=O-1072;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music nested return reused ACK");mp();
   transport.publish_environment({true,false,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music focus loss");transport.publish_environment({true,true,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music focus return reused ACK");mp();
   c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002D6C54(c);flush();check(co.owner()!=Owner::music_hall&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music exit lease");
   c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D4378(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Music return lent Extra ACK");ep();
  }
  {constexpr unsigned ENTRY=E-64,O=ENTRY-4000,G=O+1040;
   ps2::st16(E+2510,5);c={};c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;c.r[2].w[0]=1;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D42B4(c);
   std::fill(ram.begin()+O-128,ram.begin()+O+4000,0);
   c={};c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d435c;equipment_hook_002D7034(c);flush();check(co.owner()!=Owner::movie_theater,"Movie borrowed Music origin");
   c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d434c;equipment_hook_002D7034(c);
   ps2::st32(O+3984,0x2d434c);ps2::st32(O+8,O);ps2::st32(O+28,1);ps2::st32(O+1032,1);
   constexpr unsigned cb[]={0x2d6cd0,0x2d6d5c,0,0x2d6d64};for(unsigned i=0;i<4;++i)ps2::st32(O+12+4*i,cb[i]);ps2::st32(O+32,0x2d6dc4);ps2::st32(O+432,0x2d6f10);
   c={};c.r[29].w[0]=O;equipment_hook_002D7098(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=O;c.r[31].w[0]=0x2d70a4;equipment_hook_0013CC38(c);ps2::st32(O-16,0x2d70a4);
   auto init_movie=[&](){
    c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;movie_theater_map(c,0,0);
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_list_initialize(c,0,0);
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[5].w[0]=7;c.r[6].w[0]=ps2::ld32(O+3976);c.r[7].w[0]=1;c.r[8].w[0]=O+3328;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_constructor(c,0,0);
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_selector_activate(c,0,0);
    ps2::st32(G+2144,0);ps2::st16(G+1092,0);ps2::st16(G+1088,0);ps2::st16(G+58+1030,0);
    c={};c.r[16].w[0]=O;c.r[29].w[0]=O-64;ps2::st32(O-56,0x13cca4);equipment_hook_002D6F00(c);flush();
   };
   std::fill(ram.begin()+0xc3f887,ram.begin()+0xc3f887+23,0);ram[0xc3f887+3]=1;ram[0xc3f887+14]=255;init_movie();
   check(co.owner()==Owner::movie_theater&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie missing separate owner or early ACK");
   auto mb=[&](){c={};c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;equipment_hook_002D6D64(c);};
   auto me=[&](){c.r[16].w[0]=G;c.r[29].w[0]=O-80;ps2::st32(O-64,0x13cd50);equipment_hook_002D6DB0(c);};
   auto mp=[&](){mb();me();submit();};
   mb();submit();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie partial draw");mp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie complete ACK");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Movie invented pointer");
   for(unsigned off:{0u,8u,12u,28u,32u,432u,1032u,1040u,1052u,1068u,1076u,3328u,3332u,3928u,3976u,3984u}){const auto old=ps2::ld32(O+off);ps2::st32(O+off,old^1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie source drift");ps2::st32(O+off,old);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie repair reused ACK");mp();}
   for(unsigned off:{0u,4u,8u,12u}){const auto old=ps2::ld32(0x896a00+off);ps2::st32(0x896a00+off,old^1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie changed source command identity");ps2::st32(0x896a00+off,old);mp();}
   // Simulate the exact selector/return seams while a media call is in progress.
   c={};c.r[17].w[0]=O;c.r[29].w[0]=O-80;c.r[2].w[0]=1;ps2::st32(O-56,0x13cd18);equipment_hook_002D6F30(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie playback inherited list ACK");mp();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie hidden playback accepted list draw");
   c={};c.r[17].w[0]=O;c.r[29].w[0]=O-80;ps2::st32(O-56,0x765432);equipment_hook_002D7018(c);mp();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie forged media return");
   c={};c.r[17].w[0]=O;c.r[29].w[0]=O-80;ps2::st32(O-56,0x13cd18);equipment_hook_002D7018(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie return reused ACK");mp();
   // Real transformed update executes both suspension and return hooks; endpoints capture only.
   for(unsigned row=0;row<3;++row)for(unsigned button:{0u,0x10u,0x40u,0x2000u,0x4000u}){
    init_movie();ps2::st16(G+1088,row);ps2::st16(G+58+1030,row);mp();ps2::st32(0xadea30,button);ps2::st32(0xadea28,button);movie_calls.clear();
    c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd18;movie_playback_checks=0;movie_playback_probe=[](){++movie_playback_checks;check(co.owner()==Owner::none&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie real playback endpoint owns hidden list keys");};movie_capture=true;movie_owned_update(c,0,0);movie_capture=false;movie_playback_probe=nullptr;check(movie_playback_checks==(button==0x2000?1u:0u),"Movie playback observer boundary count");
    check(c.pc==0x13cd18&&c.r[2].sw[0]==(button==0x4000?1:-1),"Movie owned native handler return");flush();if(button==0x2000)check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie actual media return reused ACK");
    check((button==0x2000)==!movie_calls.empty(),"Movie owned command capture");
   }
   ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);init_movie();mp();
   // Index zero remains available even when every unlock byte is zero.
   ram[0xc3f887+3]=ram[0xc3f887+14]=0;flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie availability drift");init_movie();check(ps2::ld32(O+3976)==1,"Movie first entry missing");mp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie always-available first entry lease");
   c={};c.r[4].w[0]=O-1024;c.r[5].w[0]=0;c.r[29].w[0]=O-1024;c.r[31].w[0]=0x765432;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie unknown nested child");c.r[16].w[0]=O-1024;c.r[29].w[0]=O-1072;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie nested return reused ACK");mp();
   transport.publish_environment({true,false,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie focus loss");transport.publish_environment({true,true,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie focus return reused ACK");mp();
   c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002D70AC(c);flush();check(co.owner()!=Owner::movie_theater&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie destruction leaked lease");
   c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D4378(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Movie exit lent Extra ACK");ep();
  }
  {constexpr unsigned ENTRY=E-64,O=ENTRY-7168,P=O+1452,W=P+28,CTX=::at1::backdrop::display;
   ps2::st16(E+2510,1);c={};c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;c.r[2].w[0]=1;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D42B4(c);
   std::fill(ram.begin()+O-512,ram.begin()+ENTRY,0);
   c={};c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d433c;equipment_hook_002D5984(c);flush();check(co.owner()!=Owner::reyvateil,"Reyvateil borrowed Gallery origin");
   c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d430c;equipment_hook_002D5984(c);
   ps2::st32(O+7152,0x2d430c);ps2::st32(O+8,O);ps2::st32(O+28,6);ps2::st32(O+1032,1);
   constexpr unsigned cb[]={0x2d47e8,0x2d4920,0,0x2d4928},init[]={0x2d4c8c,0x2d4f18,0x2d5110,0x2d5280,0x2d55bc,0x2d56bc},update[]={0x2d4dec,0x2d4fe8,0x2d51dc,0x2d5490,0x2d5668,0x2d58a8};
   for(unsigned i=0;i<4;++i)ps2::st32(O+12+4*i,cb[i]);for(unsigned i=0;i<6;++i){ps2::st32(O+32+4*i,init[i]);ps2::st32(O+432+4*i,update[i]);}
   c={};c.r[29].w[0]=O;equipment_hook_002D5A60(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[31].w[0]=0x2d5a6c;equipment_hook_0013CC38(c);ps2::st32(O-16,0x2d5a6c);
   auto initialize=[&](){reyv_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cca4;reyv_initialize(c,0,0);check(c.pc==0x13cca4,"Reyvateil initializer return");for(unsigned tick=0;tick<16;++tick){c={};c.budget=1000000;c.r[4].w[0]=CTX;c.r[5].w[0]=P;c.r[29].w[0]=O-256;c.r[31].w[0]=0x765432;reyv_popup_draw(c,0,0);check(c.pc==0x765432,"Reyvateil opening draw return");}reyv_capture=false;};
   auto sync=[&](){const auto row=ps2::ld16(W+1030);ps2::st32(O+7076,row);ps2::st32(O+7136,5);ps2::st32(0xc3ee20,302+row);ps2::st32(0xc3ee24,302+row);ps2::st32(0xc3ee28,128);ps2::st32(0xc3ee2c,0);ps2::st32(0xc3ee30,0x808080);ps2::st32(0xc3ee34,0);ps2::st32(0xc3ee38,0);};
   reyv_available=7;initialize();sync();
   // Authored template buffers and actor-stat records; resource loads remain captured.
   ps2::st32(O+3660,0x1400000);ps2::st32(O+3760,0x1401000);ps2::st32(O+3860,0x1402000);
   for(unsigned id:{1u,2u,7u})ps2::st8(0x1300000+256*id+73,5);
   flush();check(co.owner()==Owner::reyvateil&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil separate lifetime");
   auto rp=[&](bool ok=true,bool image=true){reyv_capture=gallery_capture=true;gallery_skip_image=!image;gallery_image_packets=0;c={};c.budget=1000000;c.r[4].w[0]=CTX;c.r[5].w[0]=O;c.r[29].w[0]=O-(ps2::ld16(O+2)==4?208u:ps2::ld16(O+2)==1?128u:48u);c.r[31].w[0]=0x13cd50;reyv_draw(c,0,0);reyv_capture=gallery_capture=false;gallery_skip_image=false;check(c.pc==0x13cd50&&gallery_image_packets==(image?1u:0u),"Reyvateil actual image path");auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f,ok);flush();};
   rp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil actual image ACK");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Reyvateil invented pointer");
   rp(false);check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed Reyvateil Present revoked the still-visible lease");rp();rp(true,false);check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil skipped image");rp();
   for(unsigned off:{0u,8u,12u,28u,32u,432u,1032u,1452u,1464u,1468u,1476u,2504u,2508u,2516u,2522u,2528u,3612u,3616u,3624u,3632u,7076u,7136u,7152u}){auto v=ps2::ld32(O+off);ps2::st32(O+off,v^(off==2516?256:1));flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil source drift");ps2::st32(O+off,v);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil repair inherited ACK");rp();}
   for(unsigned address:{0xc3ee20u,0xc3ee24u,0xc3ee28u}){auto v=ps2::ld32(address);ps2::st32(address,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil image identity/visibility drift");ps2::st32(address,v);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil image repair reused ACK");rp();}
   constexpr unsigned actor_ids[]={1,2,7};for(unsigned i=0;i<3;++i){const auto table=0x6f2028+4*actor_ids[i],record=O+3616+8*i,v=ps2::ld32(table);ps2::st32(table,v+4);ps2::st32(record,v+4);flush();rp();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil coordinated label-table drift");ps2::st32(table,v);ps2::st32(record,v);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil label repair reused ACK");rp();}
   for(unsigned mask=0;mask<7;++mask){reyv_available=mask;initialize();sync();flush();check(co.owner()!=Owner::reyvateil,"Reyvateil sparse map reinterpreted");}
   reyv_available=7;initialize();sync();flush();rp();
   for(unsigned stage:{1u,2u,3u,4u,5u}){ps2::st16(O+2,stage);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil unqualified stage");ps2::st16(O+2,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil stage return reused ACK");rp();}
   ps2::st32(0xadea28,32768);rp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil root Square wrongly hidden");ps2::st32(0xadea28,0);
   for(unsigned key:{64u,64u,16u,8192u,16384u}){
    ps2::st16(0xadea42,0);ps2::st16(0xadea46,0);ps2::st32(0xadea30,key);ps2::st32(0xadea28,key);auto row=ps2::ld16(W+1030);reyv_child_calls=0;reyv_capture=gallery_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd18;reyv_update(c,0,0);reyv_capture=gallery_capture=false;
    check(c.pc==0x13cd18&&c.r[2].sw[0]==(key==16384?1:-1),"Reyvateil original Cancel");if(key==64)check(ps2::ld16(W+1030)==row+1,"Reyvateil original Down");if(key==16)check(ps2::ld16(W+1030)==row-1,"Reyvateil original Up");check(reyv_child_calls==(key==8192?1u:0u),"Reyvateil original child dispatch");sync();flush();rp();
   }
   ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);
   transport.publish_environment({true,false,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil focus lost");transport.publish_environment({true,true,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil focus return reused ACK");rp();
   {constexpr unsigned Q=O+2532,V=Q+28;
    // Exact nested framework frame, then actual option initializer/opening draw.
    ps2::st32(O-56,0x13cd18);c={};c.r[4].w[0]=O;c.r[5].w[0]=1;c.r[29].w[0]=O-80;c.r[31].w[0]=0x2d4ee0;equipment_hook_0013CC38(c);
    ps2::st32(O-96,0x2d4ee0);ps2::st16(O+834,0);ps2::st16(O,1);ps2::st16(O+2,1);ps2::st32(O+1032,2);
    reyv_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-128;c.r[31].w[0]=0x13cca4;reyv_child_initialize(c,0,0);reyv_capture=false;check(c.pc==0x13cca4,"Reyvateil option initializer return");flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil option opening inherited root ACK");
    for(unsigned tick=0;tick<16;++tick){reyv_capture=true;c={};c.budget=1000000;c.r[4].w[0]=CTX;c.r[5].w[0]=Q;c.r[29].w[0]=O-320;c.r[31].w[0]=0x765432;reyv_popup_draw(c,0,0);reyv_capture=false;}
    rp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil options image ACK");
    for(unsigned address:{O-56,O-96,O+834}){const auto old=ps2::ld32(address);ps2::st32(address,old^1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil nested return chain drift");ps2::st32(address,old);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil nested repair reused ACK");rp();}
    rp(false);check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed Reyvateil options Present revoked the still-visible lease");rp();rp(true,false);check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil options missing image");rp();
    ps2::st32(0xadea28,32768);rp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil options Square wrongly hides overlay");ps2::st32(0xadea28,0);
    for(unsigned off:{0u,2u,1032u,2532u,2544u,2548u,2552u,2556u,3584u,3588u,3596u,3602u,3608u,3636u,3640u,3648u,3656u}){auto v=ps2::ld32(O+off);ps2::st32(O+off,v^(off==3596?256:1));flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil option source drift");ps2::st32(O+off,v);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil option repair reused ACK");rp();}
    for(unsigned i=0;i<3;++i){const auto table=0xa3ad50+4*i,record=O+3640+8*i,v=ps2::ld32(table);ps2::st32(table,v+4);ps2::st32(record,v+4);flush();rp();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil option coordinated label drift");ps2::st32(table,v);ps2::st32(record,v);rp();}
    for(unsigned key:{64u,64u,16u,16u}){const auto before=ps2::ld16(V+1030);ps2::st16(0xadea42,0);ps2::st16(0xadea46,0);ps2::st32(0xadea30,key);ps2::st32(0xadea28,key);reyv_capture=gallery_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-128;c.r[31].w[0]=0x13cd18;reyv_child_update(c,0,0);reyv_capture=gallery_capture=false;check(c.pc==0x13cd18&&c.r[2].sw[0]==-1&&ps2::ld16(V+1030)==before+(key==64?1:-1),"Reyvateil option actual navigation");flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil option changed selection reused ACK");rp();}
    for(unsigned option=0;option<3;++option){ps2::st16(V+1030,option);rp();reyv_assert_child_suspended=true;reyv_child_calls=reyv_song_calls=0;reyv_details=2;ps2::st32(0xadea30,8192);ps2::st32(0xadea28,8192);reyv_capture=gallery_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-128;c.r[31].w[0]=0x13cd18;reyv_child_update(c,0,0);reyv_capture=gallery_capture=false;check(c.pc==0x13cd18&&c.r[2].sw[0]==-1,"Reyvateil option original confirm return");check(option==2?(reyv_song_calls==1&&reyv_song_actor==ps2::ld32(O+7076)):(reyv_child_calls==1&&reyv_next_stage==(option==0?2u:5u)),"Reyvateil option original destination");reyv_assert_child_suspended=false;sync();flush();check(!reyv_lease_active(),"Reyvateil child return reused predispatch ACK");rp();check(reyv_lease_active(),"Reyvateil child return fresh ACK missing");}
    ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);
    // Stop the real options update at its stage-4 framework dispatch boundary.
    ps2::st16(V+1030,0);ps2::st32(O+7136,0);rp();reyv_hold_stage4=reyv_assert_child_suspended=reyv_capture=gallery_capture=true;
    ps2::st32(0xadea30,8192);ps2::st32(0xadea28,8192);c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-128;c.r[31].w[0]=0x13cd18;reyv_child_update(c,0,0);reyv_hold_stage4=reyv_assert_child_suspended=reyv_capture=gallery_capture=false;
    check(c.pc==0x13cc38&&c.r[29].w[0]==O-160&&c.r[31].w[0]==0x2d50b0&&c.r[5].w[0]==4&&ps2::ld8(Q+1070)==0,"Reyvateil exact stage4 dispatch");
    equipment_hook_0013CC38(c);ps2::st32(O-176,0x2d50b0);ps2::st16(O+836,1);ps2::st16(O,4);ps2::st16(O+2,4);ps2::st32(O+1032,3);ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);flush();rp();check(!reyv_lease_active(),"Reyvateil stage4 before initializer witness");
    reyv_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-208;c.r[31].w[0]=0x13cca4;reyv_stage4_initialize(c,0,0);reyv_capture=false;check(c.pc==0x13cca4,"Reyvateil actual stage4 initialization");flush();check(!reyv_lease_active(),"Reyvateil stage4 initializer inherited ACK");rp();check(reyv_lease_active(),"Reyvateil stage4 image ACK");
    for(unsigned address:{O-144,O-176,O+836,O+3590,O+7136,O+4372}){const auto old=ps2::ld32(address);ps2::st32(address,old^1);flush();check(!reyv_lease_active(),"Reyvateil stage4 source drift");ps2::st32(address,old);flush();check(!reyv_lease_active(),"Reyvateil stage4 repair reused ACK");rp();}
    for(unsigned key:{0u,16u,64u,8192u,4096u,32768u}){ps2::st32(0xadea30,key);ps2::st32(0xadea28,key);reyv_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-208;c.r[31].w[0]=0x13cd18;reyv_stage4_update(c,0,0);reyv_capture=false;check(c.r[2].sw[0]==-1&&ps2::ld16(O)==4,"Reyvateil stage4 non-Cancel ignored");rp();check(reyv_lease_active(),"Reyvateil stage4 neutral input revoked initialized scope");}
    ps2::st32(0xadea30,16384);ps2::st32(0xadea28,16384);reyv_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-208;c.r[31].w[0]=0x13cd18;reyv_stage4_update(c,0,0);reyv_capture=false;check(c.r[2].sw[0]==1&&!reyv_lease_active(),"Reyvateil stage4 Cancel revoke");
    c.r[16].w[0]=O;c.r[29].w[0]=O-208;equipment_hook_0013CD68(c);ps2::st16(O,1);ps2::st16(O+2,1);ps2::st32(O+1032,2);
    // Resume the real suspended options handler after the captured framework return.
    reyv_capture=gallery_capture=true;c={};c.budget=1000000;c.r[17].w[0]=O;c.r[29].w[0]=O-160;reyv_child_resume(c,0,0);reyv_capture=gallery_capture=false;check(c.pc==0x13cd18&&c.r[29].w[0]==O-128&&ps2::ld8(Q+1070)==128,"Reyvateil actual options continuation");ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);sync();flush();check(!reyv_lease_active(),"Reyvateil stage4 return inherited options ACK");rp();check(reyv_lease_active(),"Reyvateil stage4 return fresh options ACK");
    for(unsigned stage:{2u,4u,5u}){c={};c.r[4].w[0]=O;c.r[5].w[0]=stage;c.r[29].w[0]=O-160;c.r[31].w[0]=0x2d50b0;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil deeper child inherited option lease");c.r[16].w[0]=O;c.r[29].w[0]=O-208;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil deeper return reused option ACK");rp();}
    ps2::st32(0xadea30,16384);ps2::st32(0xadea28,16384);reyv_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-128;c.r[31].w[0]=0x13cd18;reyv_child_update(c,0,0);reyv_capture=false;check(c.r[2].sw[0]==1,"Reyvateil options actual Cancel");flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil dimmed options retained lease");
    ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);c.r[16].w[0]=O;c.r[29].w[0]=O-128;equipment_hook_0013CD68(c);ps2::st16(O,0);ps2::st16(O+2,0);ps2::st32(O+1032,1);ps2::st8(P+1070,ps2::ld8(P+1073));ps2::st8(P+1072,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil root return reused option ACK");rp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil root restored fresh image ACK");
   }
   c={};c.r[4].w[0]=O;c.r[5].w[0]=1;c.r[29].w[0]=O-80;c.r[31].w[0]=0x2d4ee0;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil child retained root lease");c.r[16].w[0]=O;c.r[29].w[0]=O-128;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Reyvateil child return inherited ACK");rp();
   c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002D5A74(c);flush();check(co.owner()!=Owner::reyvateil,"Reyvateil destroy retained lease");
   c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D4378(c);flush();ep();
  }
  {constexpr unsigned ENTRY=E-64,O=ENTRY-27920,Q=O+1036,W=Q+4,L=O+2192,G=L+16;
   ps2::st16(E+2510,3);c={};c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;c.r[2].w[0]=1;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D42B4(c);
   std::fill(ram.begin()+O-512,ram.begin()+ENTRY,0);
   c={};c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d433c;equipment_hook_002D685C(c);flush();check(co.owner()!=Owner::grathnode,"Grathnode borrowed Gallery origin");
   c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d432c;equipment_hook_002D685C(c);
   ps2::st32(O+27904,0x2d432c);ps2::st32(O+8,O);ps2::st32(O+12,0x2d658c);ps2::st32(O+16,0x2d6620);ps2::st32(O+24,0x2d663c);ps2::st32(O+28,1);ps2::st32(O+32,0x2d66b4);ps2::st32(O+432,0x2d66f0);ps2::st32(O+1032,1);
   c.r[29].w[0]=O;equipment_hook_002D68C0(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[31].w[0]=0x2d68cc;equipment_hook_0013CC38(c);ps2::st32(O-16,0x2d68cc);
   grath_capture=true;c={};c.budget=1000000;c.r[4].w[0]=Q;c.r[29].w[0]=O-256;c.r[31].w[0]=0x765432;grath_category_activate(c,0,0);grath_capture=false;
   check(ps2::ld32(Q)==2&&ps2::ld16(W+1024)==1&&ps2::ld16(W+1026)==8&&ps2::ld16(W+1028)==4,"Grathnode actual category initializer");
   for(unsigned i=0;i<8;++i)check((ram[W+i]&3)==(i<4?0:3),"Grathnode original disabled category");
   // Bounded generic-list data represents three authored IDs; list construction is not under test.
   c={};c.budget=1000000;c.r[4].w[0]=G+58;c.r[29].w[0]=O-256;c.r[31].w[0]=0x765432;popup_initialize(c,0,0);
   c={};c.budget=1000000;c.r[4].w[0]=G+58;c.r[5].w[0]=1;c.r[6].w[0]=3;c.r[29].w[0]=O-256;c.r[31].w[0]=0x765432;popup_size(c,0,0);
   ps2::st16(G+1094,ps2::ld16(G+1094)|0x600);ps2::st16(L+4,3);ps2::st16(L+21550,3);
   ps2::st32(G,0x4207b0);ps2::st32(G+12,10);ps2::st32(G+16,4);ps2::st32(G+20,4);ps2::st32(G+24,3);ps2::st32(G+32,3);ps2::st32(G+36,L+2304);ps2::st32(G+2144,0);ps2::st16(G+1092,0);
   for(unsigned i=0;i<3;++i)ps2::st16(L+20416+2*i,100+i);ps2::st32(O+27888,4);ps2::st32(O+27892,100);
   flush();check(co.owner()==Owner::grathnode&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode missing separate owner or inherited ACK");
   auto gp=[&](bool ok=true){grath_capture=true;grath_draw_calls=0;c={};c.budget=1000000;c.r[4].w[0]=0x1110000;c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;grath_draw(c,0,0);grath_capture=false;check(c.pc==0x13cd50&&grath_draw_calls==7,"Grathnode incomplete original draw");auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f,ok);flush();};
   c={};c.r[4].w[0]=0x1110000;c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;equipment_hook_002D663C(c);submit();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode partial draw admitted");
   gp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode missing full draw ACK");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Grathnode invented pointer");
   gp(false);check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed Grathnode Present revoked the still-visible lease");gp();
   for(unsigned off:{0u,8u,12u,28u,32u,432u,1032u,1036u,2068u,2076u,2084u,2184u,2196u,2208u,2220u,2224u,2228u,2232u,2240u,2244u,3290u,3292u,3294u,3296u,22608u,23742u,27888u,27892u,27904u}){
    const auto v=ps2::ld32(O+off);ps2::st32(O+off,v^(off==2076?256:1));flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode source shape drift");ps2::st32(O+off,v);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode repair reused ACK");gp();
   }
   for(unsigned key:{0u,32u,128u,64u,16u,8192u,16384u}){
    ps2::st32(0xadea30,key);ps2::st32(0xadea28,key);const auto category=ps2::ld16(W+1028),row=ps2::ld16(G+1088);
    grath_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd18;grath_update(c,0,0);grath_capture=false;
    check(c.pc==0x13cd18&&c.r[2].sw[0]==(key==16384?1:-1),"Grathnode original list Cancel result");
    if(key==32)check(ps2::ld16(W+1028)==category+1,"Grathnode actual Right");if(key==128)check(ps2::ld16(W+1028)==category-1,"Grathnode actual Left");
    if(key==64)check(ps2::ld16(G+1088)==row+1,"Grathnode actual Down");if(key==16)check(ps2::ld16(G+1088)==row-1,"Grathnode actual Up");
    flush();if(key&&key!=16384&&key!=8192)check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode selection reused old ACK");gp();
   }
   ps2::st32(0xadea30,0);ps2::st32(0xadea28,0);
   transport.publish_environment({true,false,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode focus loss");transport.publish_environment({true,true,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode focus return reused ACK");gp();
   c={};c.r[4].w[0]=O-1024;c.r[5].w[0]=0;c.r[29].w[0]=O-1024;c.r[31].w[0]=0x765432;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode nested child");c.r[16].w[0]=O-1024;c.r[29].w[0]=O-1072;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode child return reused ACK");gp();
   c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002D68D4(c);flush();check(co.owner()!=Owner::grathnode&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Grathnode leaked lifetime");
   c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D4378(c);flush();ep();
  }
  {constexpr unsigned ENTRY=E-64,O=ENTRY-4160,G=O+1040,CTX=::at1::backdrop::display;
   ps2::st16(E+2510,4);c={};c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;c.r[2].w[0]=1;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D42B4(c);
   std::fill(ram.begin()+O-512,ram.begin()+O+4160,0);
   c={};c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d434c;equipment_hook_002D75F4(c);flush();check(co.owner()!=Owner::gallery,"Gallery borrowed Movie origin");
   c.r[29].w[0]=ENTRY;c.r[31].w[0]=0x2d433c;equipment_hook_002D75F4(c);
   ps2::st32(O+4144,0x2d433c);ps2::st32(O+8,O);ps2::st32(O+28,1);ps2::st32(O+1032,1);
   constexpr unsigned cb[]={0x2d7128,0x2d7324,0,0x2d7340};for(unsigned i=0;i<4;++i)ps2::st32(O+12+4*i,cb[i]);ps2::st32(O+32,0x2d73e0);ps2::st32(O+432,0x2d7424);
   c={};c.r[29].w[0]=O;equipment_hook_002D7658(c);c.r[4].w[0]=O;c.r[5].w[0]=0;c.r[29].w[0]=O;c.r[31].w[0]=0x2d766c;equipment_hook_0013CC38(c);ps2::st32(O-16,0x2d766c);
   auto sync_image=[&](){const auto i=ps2::ld16(O+4020+2*ps2::ld32(O+4016));const auto id=ps2::ld16(0x896b74+12*i);ps2::st32(0xc3ee20,id);ps2::st32(0xc3ee24,id);};
   auto init_gallery=[&](){
    gallery_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;gallery_map_native(c,0,0);gallery_capture=false;
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_list_initialize(c,0,0);
    c={};c.budget=1000000;c.r[4].w[0]=G;c.r[5].w[0]=7;c.r[6].w[0]=ps2::ld32(O+4140);c.r[7].w[0]=1;c.r[8].w[0]=O+3328;c.r[29].w[0]=O-512;c.r[31].w[0]=0x765432;music_constructor(c,0,0);
    ps2::st32(O+3916,0x1130000);sync_image();ps2::st32(0xc3ee28,128);ps2::st32(0xc3ee2c,0);ps2::st32(0xc3ee30,0x808080);ps2::st32(0xc3ee34,0);ps2::st32(0xc3ee38,0);
    c={};c.r[16].w[0]=O+3916;c.r[29].w[0]=O-64;ps2::st32(O-56,0x13cca4);equipment_hook_002D7414(c);flush();
   };
   std::fill(ram.begin()+0xc3f823,ram.begin()+0xc3f823+60,0);ram[0xc3f823]=1;init_gallery();
   check(co.owner()==Owner::gallery&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery premature admission");
   auto gb=[&](){c={};c.r[4].w[0]=CTX;c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;equipment_hook_002D7340(c);};
   auto ge=[&](){c.r[29].w[0]=O-80;ps2::st32(O-64,0x13cd50);equipment_hook_002D73D0(c);};
   auto gp=[&](bool ok=true,bool image=true,unsigned primitives=1){gallery_capture=true;gallery_skip_image=!image;gallery_image_packets=0;c={};c.budget=1000000;c.r[4].w[0]=CTX;c.r[5].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd50;gallery_draw_native(c,0,0);gallery_capture=false;check(c.pc==0x13cd50&&gallery_image_packets==(image?primitives:0),"Gallery native image callback boundary");gallery_skip_image=false;auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f,ok);flush();};
   gb();ge();submit();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery callback without image forged ACK");
   for(bool hidden:{false,true}) {
    ps2::st32(0xadea28,hidden?32768:0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery overlay transition reused ACK");gp();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery actual image ACK missing");
    check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Gallery invented pointer");
    ps2::st32(0xc3ee28,0);flush();gp(true,true,28);check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery invisible selected image admitted");
    ps2::st32(0xc3ee28,64);flush();gp(true,true,28);check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery blended selected image missing ACK");
    ps2::st32(0xc3ee28,128);gp();
    gp(false);check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed Gallery Present revoked the still-visible lease");gp();gp(true,false);check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery skipped image accepted overlay ACK");gp();
    for(unsigned off:{0u,8u,12u,28u,32u,432u,1032u,1040u,1052u,1064u,1068u,1076u,3328u,3332u,4020u,4140u,4144u}){const auto old=ps2::ld32(O+off);ps2::st32(O+off,old^1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery source drift");ps2::st32(O+off,old);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery repair reused ACK");gp();}
    for(unsigned a:{0xc3ee20u,0xc3ee24u}){const auto old=ps2::ld32(a);ps2::st32(a,old+1);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery wrong image ID");ps2::st32(a,old);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery image repair reused ACK");gp();}
    for(unsigned edge:{32u,128u,1024u,2048u,16384u}) {
     ps2::st16(0xadea42,0);ps2::st16(0xadea46,0);ps2::st32(0xadea30,edge);gallery_resources.clear();gallery_capture=true;c={};c.budget=1000000;c.r[4].w[0]=O;c.r[29].w[0]=O-48;c.r[31].w[0]=0x13cd18;gallery_update_native(c,0,0);gallery_capture=false;
     check(c.pc==0x13cd18&&c.r[2].sw[0]==(edge==16384?1:-1),"Gallery native handler result");
     if(edge!=16384){check(gallery_resources.size()==1,"Gallery actual resource request");const auto i=ps2::ld16(O+4020+2*ps2::ld32(O+4016));check(gallery_resources[0]==int(ps2::ld16(0x896b74+12*i)),"Gallery resource ordinal mixup");}
     flush();sync_image();ps2::st32(0xc3ee28,128);ps2::st32(0xc3ee2c,0);gp();
    }
    ps2::st32(0xadea30,0);transport.publish_environment({true,false,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery focus loss");transport.publish_environment({true,true,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery focus return reused ACK");gp();
   }
   c={};c.r[4].w[0]=O-1024;c.r[5].w[0]=0;c.r[29].w[0]=O-1024;c.r[31].w[0]=0x765432;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery nested child inherited keys");c.r[16].w[0]=O-1024;c.r[29].w[0]=O-1072;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery child return reused ACK");gp();
   ps2::st32(0xadea28,0);c.r[16].w[0]=O;c.r[29].w[0]=O-48;equipment_hook_0013CD68(c);c.r[29].w[0]=O;equipment_hook_002D7674(c);flush();check(co.owner()!=Owner::gallery&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Gallery lifetime leaked");
   c.r[16].w[0]=E;c.r[29].w[0]=ENTRY;ps2::st32(ENTRY+8,0x13cd18);equipment_hook_002D4378(c);flush();ep();
  }
  transport.publish_environment({true,false,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra focus loss");transport.publish_environment({true,true,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra focus return ACK");ep();
  c.r[16].w[0]=E;c.r[29].w[0]=E-48;equipment_hook_0013CD68(c);c.r[29].w[0]=E;equipment_hook_002D43FC(c);flush();check(co.owner()!=Owner::title_extra&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Extra leaked lifetime");
  c.r[16].w[0]=TO;c.r[29].w[0]=UPDATE;ps2::st32(UPDATE+16,0x13cd18);equipment_hook_002D3D9C(c);present();
  transport.publish_environment({true,false,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title focus loss");transport.publish_environment({true,true,wide,wide?36u:35u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title focus return inherited ACK");present();
  c.r[16].w[0]=TO;c.r[29].w[0]=TO-48;equipment_hook_0013CD68(c);c.r[29].w[0]=TO;equipment_hook_002D3E60(c);flush();check(co.owner()!=Owner::title,"title wrapper lifetime leaked");
 }
 // Title Load uses a distinct source origin, not an in-game main-menu bypass.
 for(bool wide:{false,true}){
  transport.publish_environment({true,true,wide,wide?34u:33u});flush();
  constexpr unsigned TO=0x1700000,ENTRY=TO-80,LOOP=ENTRY-64,GP=0xb00000,SAVE=0xd178c0;
  std::fill(ram.begin()+TO-256,ram.begin()+TO+2464,0);std::fill(ram.begin()+SAVE,ram.begin()+SAVE+63104,0);
  ps2::st32(TO+8,TO);ps2::st32(TO+28,4);ps2::st32(TO+2448,0x14377c);ps2::st32(TO-16,0x2d3e60);ps2::st32(ENTRY+16,0x13cd18);
  constexpr unsigned callbacks[]={0x2d333c,0x2d3448,0,0x2d3504},ini[]={0x2d379c,0x2d3834,0x2d3940,0x2d3a00},update[]={0x2d37f4,0x2d3868,0x2d395c,0x2d3bec};
  for(unsigned i=0;i<4;++i){ps2::st32(TO+12+i*4,callbacks[i]);ps2::st32(TO+32+i*4,ini[i]);ps2::st32(TO+432+i*4,update[i]);}
  c={};c.r[4].w[0]=TO;c.r[5].w[0]=0;c.r[29].w[0]=TO;c.r[31].w[0]=0x2d3e60;equipment_hook_0013CC38(c);
  ps2::st16(TO,3);ps2::st32(TO+1032,1);ps2::st32(TO+2412,1);ps2::st16(TO+2378,1);ps2::st32(TO+2396,1);
  auto enter=[&](unsigned caller){c={};c.r[29].w[0]=ENTRY;c.r[31].w[0]=caller;c.r[28].w[0]=GP;c.r[16].w[0]=TO;equipment_hook_0030C3E0(c);};
  auto loop=[&](){c.r[29].w[0]=LOOP;c.r[28].w[0]=GP;equipment_hook_0030C0F0(c);};
  auto draw=[&](){c.r[29].w[0]=LOOP;c.r[28].w[0]=GP;c.r[18].w[0]=0xade9c0;equipment_hook_0030C314(c);equipment_hook_0030C334(c);};
  auto present=[&](){draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
  ps2::st32(GP-20544,SAVE);ps2::st32(ENTRY-16,0x2d3ca4);ps2::st32(LOOP+24,0x30c438);ps2::st16(SAVE+63078,2);ps2::st16(SAVE+63076,2);
  enter(0x2bf34c);loop();flush();check(co.owner()!=Owner::save_slots,"title accepted in-game caller");
  ps2::st32(TO+2448,0);enter(0x2d3ca4);loop();flush();check(co.owner()!=Owner::save_slots,"title accepted unproven outer caller");ps2::st32(TO+2448,0x14377c);
  enter(0x2d3ca4);loop();flush();check(co.owner()==Owner::save_slots&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title Load inherited ACK");
  present();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title Load ACK missing");check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"title Load invented pointer");
  for(unsigned offset:{0u,8u,12u,24u,28u,32u,444u,1032u,2396u,2412u,2448u}){
   unsigned old=ps2::ld32(TO+offset);ps2::st32(TO+offset,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title Load drift retained lease");ps2::st32(TO+offset,old);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title Load repair reused ACK");present();
  }
  for(unsigned selected=0;selected<12;++selected)for(unsigned button:{0x10u,0x40u,0x2000u,0x4000u}){
   ps2::st8(0xc3f958+selected*48,1);ps2::st8(0xc3f959+selected*48,0);ps2::st16(SAVE+63090,selected);ps2::st16(SAVE+63040,0);ps2::st32(0xadea30,button);ps2::st16(0xadea40,0);ps2::st16(0xadea44,0);
   c={};c.budget=1000000;c.r[28].w[0]=GP;c.r[29].w[0]=LOOP-1024;c.r[31].w[0]=0x765432;save_slots_native(c,0,0);
   check(c.pc==0x765432&&ps2::ld16(SAVE+63090)==(button==0x10?(selected+11)%12:button==0x40?(selected+1)%12:selected),"title Load native navigation");
   check(c.r[2].w[0]==(button==0x2000?1u:button==0x4000?2u:0u),"title Load native result");
  }
  ps2::st32(0xadea30,0);c.r[4].w[0]=0x1600000;c.r[5].w[0]=0;c.r[29].w[0]=LOOP-1024;c.r[31].w[0]=0x765432;equipment_hook_0013CC38(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title Load admitted nested framework");c.r[16].w[0]=0x1600000;c.r[29].w[0]=LOOP-1072;equipment_hook_0013CD68(c);present();
  transport.publish_environment({true,false,wide,wide?34u:33u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title Load retained focus lease");transport.publish_environment({true,true,wide,wide?34u:33u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title Load focus reused ACK");present();
  c.r[29].w[0]=LOOP;equipment_hook_0030C34C(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"title Load loop exit retained ACK");c.r[29].w[0]=ENTRY-32;equipment_hook_0030C4D4(c);
  c.r[16].w[0]=TO;c.r[29].w[0]=TO-48;equipment_hook_0013CD68(c);flush();check(co.owner()!=Owner::save_slots,"title Load lifetime leaked");
 }
 for(bool wide:{false,true}){
 transport.publish_environment({true,true,wide,wide?18u:17u});flush();
 constexpr unsigned PARENT=0x1700000,PSTACK=0x1b00000,SS=PSTACK-64,SHOP=SS-73584,G=SHOP+2224;
 std::fill(ram.begin()+PARENT,ram.begin()+PARENT+2290,0);ps2::st32(PARENT+432,0x2e4bd4);ps2::st16(PARENT+2288,7);
 c={};c.r[4].w[0]=PARENT;c.r[29].w[0]=PSTACK;equipment_hook_0013CC38(c);
 c.r[16].w[0]=PARENT;c.r[4].w[0]=7;c.r[29].w[0]=SS;c.r[31].w[0]=0x2e4bfc;ps2::st32(SS+8,0);equipment_hook_002DD488(c);flush();
 check(co.owner()!=Owner::shop,"Shop unknown parent call acquired owner");
 c.r[29].w[0]=SS;ps2::st32(SS+8,0x13cd18);equipment_hook_002DD488(c);
 std::fill(ram.begin()+SHOP,ram.begin()+SS,0);ps2::st32(SS-8,0x2e4bfc);ps2::st32(SHOP+8,SHOP);
 ps2::st32(SHOP+12,0x2dbaf0);ps2::st32(SHOP+16,0x2dbb7c);ps2::st32(SHOP+20,0x2dbba0);ps2::st32(SHOP+24,0x2dbba8);
 constexpr unsigned shi[]={0x2dbd78,0x2dbeb4,0x2dc058,0x2dc1b0,0x2dc290,0x2dc2bc,0x2dc5a8,0x2dc650,0x2dc810,0x2dc9f8,0x2dcc7c,0x2dcd3c,0x2dcd68,0x2dcf5c,0x2dd004,0x2dd1c4,0x2dd340};
 constexpr unsigned shu[]={0x2dbe68,0x2dbfd0,0x2dc184,0x2dc1f0,0x2dc298,0x2dc534,0x2dc5e8,0x2dc770,0x2dc908,0x2dcc08,0x2dcc9c,0x2dcd44,0x2dcee8,0x2dcf9c,0x2dd124,0x2dd2bc,0x2dd460};
 for(unsigned i=0;i<17;++i){ps2::st32(SHOP+32+i*4,shi[i]);ps2::st32(SHOP+432+i*4,shu[i]);}
 ps2::st32(SHOP+28,17);ps2::st16(SHOP+1038,7);ps2::st16(SHOP,3);c.r[29].w[0]=SHOP;equipment_hook_002DD4F8(c);
 c.r[4].w[0]=SHOP;c.r[29].w[0]=SHOP;equipment_hook_0013CC38(c);ps2::st32(SHOP+1032,1);flush();
 check(co.owner()==Owner::shop&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop inherited lease");
 auto shop_draw=[&](){c.r[5].w[0]=SHOP;c.r[29].w[0]=SHOP-48;c.r[31].w[0]=0x13cd50;equipment_hook_002DBBA8(c);
  ps2::st32(SHOP-80+16,0x13cd50);c.r[17].w[0]=0xade9c0;equipment_hook_002DBD68(c);};
 auto shop_ack=[&](){shop_draw();auto f=ps2::frame_count()+1;clock_at(f);co.on_frame_submitted(ram,f,false);ack(f);flush();};
 shop_ack();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop draw ACK missing");
 check(!transport.click(ps2::frame_count(),10000,10000,false).owned,"Shop invented pointer surface");
 // Actual root Buy/Sell/Back menu, including native cross-unit continuation.
 for(unsigned selected:{0u,1u})for(unsigned button:{0x2000u,0x4000u}){
  ps2::st16(SHOP,1);shop_ack();mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+SHOP+1076);
  ps2::st32(SHOP+2124,0x3f800000);ps2::st16(SHOP+2106,selected);ps2::st16(SHOP+2192,0);ps2::st16(SHOP+2194,1);
  ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[4].w[0]=SHOP;c.r[29].w[0]=SHOP-512;c.r[31].w[0]=0x765432;shop_root_native(c,0,0);
  check(c.pc==0x765432&&c.r[2].sw[0]==-1&&ps2::ld16(SHOP)==(button==0x4000?16u:selected==0?2u:9u),"Shop root original selection");
  flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop root transition inherited ACK");
 }
 // Quantity mutations use the real native control, not synthesized results.
 constexpr unsigned Q=SHOP+73360,NUM=Q+48;
 for(unsigned phase:{6u,13u})for(unsigned count:{1u,5u,9u})for(unsigned button:{0x10u,0x40u,0x2000u,0x4000u}){
  ps2::st16(SHOP,phase);ps2::st32(Q+84,0x10000);ps2::st32(NUM,1|2|8|16);ps2::st32(NUM+4,count);ps2::st32(NUM+8,1);ps2::st32(NUM+12,9);ps2::st32(NUM+16,1);ps2::st32(NUM+20,0);shop_ack();
  check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop quantity source ACK missing");
  ps2::st32(0xadea28,0);ps2::st32(0xadea30,button);ps2::st16(0xadea40,0);ps2::st16(0xadea44,0);
  c={};c.budget=1000000;c.r[4].w[0]=SHOP;c.r[29].w[0]=SHOP-512;c.r[31].w[0]=0x765432;
  if(phase==6)shop_buy_quantity(c,0,0);else shop_sell_quantity(c,0,0);
  unsigned expected=button==0x10?std::min(9u,count+1):button==0x40?std::max(1u,count-1):count;
  check(c.pc==0x765432&&c.r[2].sw[0]==-1&&ps2::ld32(NUM+4)==expected&&ps2::ld16(Q+80)==expected,"Shop original quantity clamp/result");
  check(ps2::ld16(SHOP)==(button==0x2000?(phase==6?7u:14u):button==0x4000?(phase==6?3u:10u):phase),"Shop quantity original transition");
  check(ps2::ld32(0xadea30)==button,"Shop quantity rewrote pad");flush();
  if(button==0x2000||button==0x4000)check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop quantity ACK crossed phase");
 }
 ps2::st32(0xadea30,0);ps2::st16(SHOP,6);ps2::st32(Q+84,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"inactive quantity retained lease");
 ps2::st16(SHOP,3);shop_ack();
 // Original Yes/No prompt handlers stop at the next phase; transaction
 // routines are never invoked. Currency/inventory storage is not touched.
 for(unsigned phase:{7u,14u})for(unsigned selected:{0u,1u})for(unsigned button:{0x2000u,0x4000u}){
  ps2::st16(SHOP,phase);shop_ack();mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+SHOP+1076);
  ps2::st32(SHOP+2124,0x3f800000);ps2::st16(SHOP+2106,selected);ps2::st16(SHOP+2192,0);ps2::st16(SHOP+2194,1);
  ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[4].w[0]=SHOP;c.r[29].w[0]=SHOP-512;c.r[31].w[0]=0x765432;
  if(phase==7)shop_buy_confirmation(c,0,0);else shop_sell_confirmation(c,0,0);
  unsigned expected=button==0x2000&&selected==0?(phase==7?8u:15u):(phase==7?5u:12u);
  check(c.pc==0x765432&&c.r[2].sw[0]==-1&&ps2::ld16(SHOP)==expected,"Shop native Yes/No transition");
  check(ps2::ld32(0xadea30)==button,"Shop confirmation rewrote pad");flush();
  check(co.owner()==Owner::none&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop prompt authorized transaction phase");
 }
 ps2::st32(0xadea30,0);ps2::st16(SHOP,3);shop_ack();
 // A phase change between draw begin/end cannot reuse the previous image.
 ps2::st16(SHOP,3);c.r[5].w[0]=SHOP;c.r[29].w[0]=SHOP-48;c.r[31].w[0]=0x13cd50;equipment_hook_002DBBA8(c);
 ps2::st16(SHOP,10);ps2::st32(SHOP-80+16,0x13cd50);c.r[17].w[0]=0xade9c0;equipment_hook_002DBD68(c);
 submit(ps2::frame_count()+1);ack(ps2::frame_count());flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop mixed-phase draw admitted");
 shop_ack();shop_draw();submit(ps2::frame_count()+1);ack(ps2::frame_count(),false);flush();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"failed Shop Present revoked the still-visible lease");shop_ack();
 for(unsigned phase:{3u,10u})for(unsigned button:{0x2000u,0x4000u}){
  ps2::st16(SHOP,phase);flush();shop_ack();
  mf::fixture();std::copy(ram.begin()+mf::N+28,ram.begin()+mf::N+28+1060,ram.begin()+G+58);
  ps2::st16(SHOP+3312,0);ps2::st16(G+1092,0);ps2::st32(G+12,1);ps2::st32(G+2144,0);ps2::st16(SHOP+1044,0);ps2::st16(SHOP+63376,0);
  ps2::st32(0xadea30,button);c={};c.budget=1000000;c.r[4].w[0]=SHOP;c.r[29].w[0]=SHOP-512;c.r[31].w[0]=0x765432;
  if(phase==3)shop_buy_native(c,0,0);else shop_sell_native(c,0,0);
  check(c.pc==0x765432&&c.r[2].sw[0]==-1,"Shop original stage return");
  check(ps2::ld16(SHOP)==(button==0x4000?1u:phase==3?4u:11u),"Shop original list action transition");
  check(ps2::ld32(0xadea30)==button,"Shop adapter changed pad");flush();
  check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop transaction phase inherited lease");
 }
 ps2::st32(0xadea30,0);ps2::st16(SHOP,3);shop_ack();
 ps2::st16(SHOP,10);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop buy ACK authorized sell phase");shop_ack();
 for(unsigned i=0;i<120;++i){clock_at(ps2::frame_count()+1);flush();check(desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop held lease expired");}
 for(unsigned phase:{0u,2u,4u,5u,8u,9u,11u,12u,15u,16u,17u,65535u}){
  ps2::st16(SHOP,phase);flush();check(co.owner()==Owner::none&&!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"unsupported Shop phase borrowed owner");
  ps2::st16(SHOP,3);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop phase resume invented ACK");shop_ack();
 }
 c.r[4].w[0]=0x1600000;c.r[29].w[0]=SHOP-1024;equipment_hook_0013CC38(c);flush();check(co.owner()==Owner::none,"Shop leaked into unknown modal");
 c.r[16].w[0]=0x1600000;c.r[29].w[0]=SHOP-1072;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop modal resume invented ACK");shop_ack();
 ps2::st32(SHOP+432+3*4,0);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop changed callback kept lease");ps2::st32(SHOP+432+3*4,shu[3]);shop_ack();
 transport.publish_environment({true,false,wide,wide?18u:17u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop focus loss kept lease");
 transport.publish_environment({true,true,wide,wide?18u:17u});flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop focus regain invented ACK");shop_ack();
 c.r[16].w[0]=SHOP;c.r[29].w[0]=SHOP-48;equipment_hook_0013CD68(c);flush();check(!desktop_input::keyboard_navigation().active(ps2::frame_count(),transport.environment()),"Shop framework exit kept lease");
 c.r[29].w[0]=SHOP;equipment_hook_002DD6C0(c);
 c.r[16].w[0]=PARENT;c.r[29].w[0]=PSTACK-48;equipment_hook_0013CD68(c);flush();
 }
 // Right click is an original cancel operand, never a host close or focus write.
 for(bool wide:{false,true})for(unsigned mode:{0u,1u,2u}) {
  transport.publish_environment({true,true,wide,wide?32u:31u});flush();
  mf::fixture(mode);ps2::st16(mf::N+1058,0);start_menu(c,mf::N,mode);draw_menu(c);auto f=ps2::frame_count()+1;submit(f);ack(f);flush();
  auto before=ps2::ld16(mf::N+1058);check(transport.click(f,60000,60000,true).buttons==0,"main cancel global pad");selector(c);
  check(c.r[2].w[0]==2&&ps2::ld16(mf::N+1058)==before,"main right click original result/focus");
  c.r[15].w[0]=2;c.r[22].w[0]=1;c.r[29].w[0]=mf::N;ps2::st64(mf::N+44848-8,0x22222220);main_cleanup_count=0;
  native_main_cancel(c,0,0);flush();
  check(c.pc==0x22222220&&c.r[29].w[0]==mf::N+44848&&main_cleanup_count==3&&co.owner()!=Owner::main_menu,"original main cleanup/unwind");
 }
 for(int fault=0;fault<9;++fault) {
  transport.publish_environment({true,true,false,33});flush();mf::fixture();ps2::st16(mf::N+1058,0);start_menu(c);draw_menu(c);auto f=ps2::frame_count()+1;submit(f);ack(f,fault!=0);flush();
  transport.click(f,60000,60000,true);
  if(fault==1)transport.publish_environment({true,false,false,33});
  if(fault==2)transport.publish_environment({true,true,false,34});
  if(fault==3)clock_at(f+3);
  if(fault==4)ps2::st16(mf::N+1064,0x300);
  if(fault==5)ps2::st16(mf::N+1058,1);
  if(fault==6)ps2::st32(mf::N+4,35);
  if(fault==7){c.r[29].w[0]=mf::N;hook_002BF6AC(c);}
  if(fault==8){ps2::st8(mf::N+28,1);ps2::st32(0xadea30,0x2000);c.r[4].w[0]=mf::N+28;c.r[29].w[0]=mf::N-16;c.r[31].w[0]=0x2bec6c;native_confirm(c,0,0);check(c.r[2].w[0]==3,"native disabled confirm precedence");ps2::st32(0xadea30,0);}
  selector(c);check(c.r[2].w[0]!=2,"stale main right click escaped");
  c.r[29].w[0]=mf::N;hook_002BF6AC(c);c.r[29].w[0]=mf::N;hook_002BF6CC(c);
 }
 // Invalidate after staging, before the separate original cancel-read seam.
 for(int fault=0;fault<10;++fault) {
  transport.publish_environment({true,true,false,35});flush();mf::fixture();ps2::st16(mf::N+1058,0);start_menu(c);draw_menu(c);
  auto f=ps2::frame_count()+1;submit(f);ack(f);flush();transport.click(f,60000,60000,true);
  c.r[4].w[0]=mf::N+28;c.r[29].w[0]=mf::N-32;c.r[31].w[0]=0x2bec6c;ps2::st32(mf::N-16,0x2bf5b0);
  check(co.selector_pressed(c,ram,0)==0,"cancel forged confirm");
  if(fault==0)ps2::st16(mf::N+1058,1);
  if(fault==1)ps2::st16(mf::N+1064,0x300);
  if(fault==2)transport.publish_environment({true,true,false,36});
  if(fault==3)transport.publish_environment({true,false,false,35});
  if(fault==4)clock_at(f+3);
  if(fault==5)ps2::st32(mf::N+4,35);
  if(fault==6||fault==7){if(fault==6)c.r[31].w[0]+=4;else c.r[29].w[0]-=4;check(co.selector_cancel_pressed(c,ram,0)==0,"wrong main cancel source");}
  if(fault==8){draw_menu(c);clock_at(f+1);co.on_frame_submitted(ram,f+1,false);ack(f+1);flush();draw_menu(c);submit(f+2);ack(f+2);flush();}
  if(fault==9){ps2::st8(mf::N+28,1);ps2::st32(0xadea30,0x2000);c.r[4].w[0]=mf::N+28;c.r[29].w[0]=mf::N-16;c.r[31].w[0]=0x2bec6c;native_confirm(c,0,0);check(c.r[2].w[0]==3,"staged native disabled confirm precedence");ps2::st32(0xadea30,0);}
  selector(c);check(c.r[2].w[0]!=2,"post-stage main cancel replay");
  c.r[29].w[0]=mf::N;hook_002BF6AC(c);c.r[29].w[0]=mf::N;hook_002BF6CC(c);
 }
 co.cancel();transport.publish({desktop_input::SurfaceKind::menu,999,38,false,false});ack(38,false);
 check(transport.click(38,100,100,false).generation==999,"retired ACK cleared another publisher");
 check(!co.bind_cold_boot(retail_sha256),"cancelled process rebound");

 std::cout<<"unified desktop coordinator PASS\n";return 0;
 }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

