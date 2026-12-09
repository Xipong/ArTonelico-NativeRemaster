#include "retail_ee_ram.hpp"
#include "packet_panel_fixture.hpp"
#include <string_view>

void scaled_sprite(Cpu&,unsigned);void strip_init(Cpu&,unsigned);void geometry_strip(Cpu&,unsigned);
void unit_0008(Cpu&c,unsigned e,unsigned d){if(e==269)strip_init(c,d);else if(e==270)strip(c,d);else throw std::runtime_error("strip endpoint");}
bool omit_center=false;
void unit_0005(Cpu&c,unsigned e,unsigned d){if(e==24)caps(c,d);else if(e==30)sprite_wrapper(c,d);else if(e==39){if(omit_center&&c.r[5].w[0]==0x411570+4*20)c.pc=c.r[31].w[0];else fill(c,d);}else if(e==88)fill_wrapper(c,d);else if(e==99)scaled_sprite(c,d);else throw std::runtime_error("unknown leaf");}


// PRODUCERS

inline std::vector<std::uint64_t> render_shop_panel(bool preview, unsigned record, unsigned mode, unsigned fault=0){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,card=0x1b00000,sp=0x1d00000;
 const unsigned base = preview ? 0x41d8d0 : 0x429510;
 const unsigned g = card + (preview ? 70768 : 2224);
 const unsigned phase = mode ? 10 : 3;
 st16(card,phase);st16(card+2,phase);st32(card+8,card);st32(card+24,0x2dbba8);
 if (preview) {
  st32(g+2576,base);st16(g+106,fault==1?4:5);st8(g+40,128);
  st32(sp+2216,0x1163f4);st32(sp+2232,g);st32(sp+2256,0x31dce0);
  st32(sp+2272,card);st32(sp+2296,fault==2?0:phase==3?0x2dbc28:0x2dbc4c);
 } else {
  st32(g,base);st32(g+12,fault==1?4:5);st32(g+16,6);st32(g+20,13);st32(g+28,13);st32(g+32,5);st32(g+40,4);st32(g+44,72);
  const unsigned offset=record>=71?48:64;
  st32(sp+2216,record>=71?0x1163f4:0x116480);st32(sp+2232,g);
  st32(sp+(record>=71?2256:2280),fault==2?0:record>=71?0x1425fc:record<6?0x1425c8:0x142658);
  st32(sp+2224+offset+64,0x14278c);st32(sp+2224+offset+96,0x2e62e4);st32(sp+2224+offset+112,phase==3?0x2dbc14:0x2dbc58);
 }
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);
 const unsigned d=base+record*48,type=ld16(d+12);
 Cpu c{};c.budget=1000000;c.r[4].w[0]=ctx;c.r[21].w[0]=d;c.r[29].w[0]=sp;
 st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0x56e298,0);
 if(type==14 || type==11 || type==26){
  c.r[29].w[0]=sp+2224;c.r[5].w[0]=d;c.r[6].w[0]=(1728+20)*16;c.r[7].w[0]=(1824+30)*16;
  c.r[31].w[0]=preview || record>=71?0x1163f4:0x116480;
  if(type==26)geometry_strip(c,0);else geometry(c,0);
  check(c.pc==(type==26?0x117e68u:0x11715cu),"original shape completion");
 } else {
  check(type==0||type==5,"icon/separator type");
  c.r[5].w[0]=ld32(d);c.r[6].w[0]=ld16(d+8);
  c.r[7].w[0]=(1728+20+ld16(d+4))*16;c.r[8].w[0]=(1824+30+ld16(d+6))*16;
  if(type==5){c.r[7].w[0]+=ld16(ld32(d)+16)*16;c.r[8].w[0]+=ld16(ld32(d)+18)*16;c.r[9].w[0]=ld32(d+16);c.r[10].w[0]=ld32(d+20);c.r[31].w[0]=0x116940;scaled_sprite(c,0);}
  else {c.r[31].w[0]=0x118b90;sprite_wrapper(c,0);}
  check(c.r[29].w[0]==sp,"original icon ABI");
 }
 auto size=ld32(ctx)-buffer;check(size&&size<16384,"packet bounds");
 std::vector<std::uint64_t> result(size/8);std::memcpy(result.data(),g_ram+buffer,size);return result;
}


void check_panels(const std::vector<std::uint8_t> &elf, bool preview) {
 if (!preview) source_memory_revision::replace_ram(g_ram);
 const unsigned base = preview ? 0x41d8d0 : 0x429510;
 const unsigned count = preview ? 19 : 77;
 const auto render = [=](unsigned record, unsigned mode, unsigned fault=0) {
  return render_shop_panel(preview, record, mode, fault);
 };
 struct Case{unsigned record;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r=0;r<count;++r){const auto t=ld16(base+r*48+12);if(t!=15&&t!=20)cases.push_back({r,render(r,0)});}
 auto old_text=render_text();
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());
 PanelFrames frames{p};
 // Packet equality cannot prove observer ownership: assert the frame-owned
 // endpoint count independently, including zero for refused source callers.

 for(const auto&t:cases){
  check(t.original.size()%10==0,"complete 80-byte sprite packets");const auto endpoints=t.original.size()/5;
  check(frames.observe([&]{return render(t.record,0);},endpoints)==t.original,"buy source packet bytes changed");
  check(frames.observe([&]{return render(t.record,1);},endpoints)==t.original,"sell source packet bytes changed");
  const auto type=ld16(base+t.record*48+12);
  if(preview ? type==0 : ((type==0&&t.record>=7)||type==11)){
   check(frames.observe([&]{return render(t.record,0,1);},0)==t.original,"wrong mode source packet changed");
   check(frames.observe([&]{return render(t.record,0,2);},0)==t.original,"wrong caller source packet changed");
  }
 }
 if (!preview) {
  constexpr unsigned icon=7,peer_type=0x429510+76*48+12;
  const auto original=ld16(peer_type);
  check(p.begin_frame(++frames.id),"table rewrite observation frame");
  render(icon,0); // populate the cache
  st16(peer_type,0);
  render(icon,0); // a different corrupted record invalidates the entire list
  st16(peer_type,original);
  render(icon,0);
  check(p.finish_frame(frames.id).ui_vertices==4,"Shop table rewrite must invalidate cached proof in the same frame");
 }
 check(frames.observe([&]{return render_text();},6)==old_text,"cached name source packet bytes changed");
 frames.check_inactive_and_movie(cases, render);
}

namespace footer_packets {
std::vector<std::uint64_t> render(unsigned record,unsigned mode,unsigned fault=0){
 constexpr unsigned ctx=0x1c00000,buffer=0x1c01000,card=0x1b00000,sp=0x1d00000;
 constexpr unsigned base=0x418500;
 st32(ctx,buffer);st32(ctx+48,1);std::memset(g_ram+buffer,0,16384);
 const unsigned d=base+record*48,type=ld16(d+12);
 Cpu c{};c.budget=1000000;c.r[4].w[0]=ctx;c.r[21].w[0]=d;c.r[29].w[0]=sp;
 st32(0x56e288,0x3f800000);st32(0x56e28c,0x3f800000);st32(0x56e298,0);
 check(record==0 && type==5,"only full-width footer background");
 c.r[5].w[0]=ld32(d);c.r[6].w[0]=ld16(d+8);
 c.r[7].w[0]=1728*16;c.r[8].w[0]=(1824+404)*16;
 c.r[7].w[0]+=ld16(ld32(d)+16)*16;c.r[8].w[0]+=ld16(ld32(d)+18)*16;
 c.r[9].w[0]=ld32(d+16);c.r[10].w[0]=ld32(d+20);c.r[31].w[0]=0x116940;scaled_sprite(c,0);
 check(c.r[29].w[0]==sp,"original background ABI");
 auto size=ld32(ctx)-buffer;check(size&&size<16384,"packet bounds");
 std::vector<std::uint64_t> result(size/8);std::memcpy(result.data(),g_ram+buffer,size);return result;
}

std::vector<std::uint64_t> render_text(unsigned record){
 check(record==1||record==2,"footer text record");
 const unsigned descriptor = 0x418500 + record * 48;
 return ::render_text(ld16(descriptor + 4), 404 + ld16(descriptor + 6));
}
void run(const std::vector<std::uint8_t> &elf) {
 struct Case{unsigned record;std::vector<std::uint64_t> original;};std::vector<Case> cases;
 for(unsigned r=0;r<1;++r){const auto t=ld16(0x418500+r*48+12);if(t!=15&&t!=20)cases.push_back({r,render(r,0)});}
 std::array<std::vector<std::uint64_t>,2> old_text{render_text(1),render_text(2)};
 std::string error;auto&p=at1_widescreen::session();check(p.bind_cold_boot(elf,error),error.c_str());
 PanelFrames frames{p};
 // Packet equality cannot prove observer ownership: assert the frame-owned
 // endpoint count independently, including zero for refused source callers.

 for(const auto&t:cases){
  check(t.original.size()%10==0,"complete 80-byte sprite packets");
  check(frames.observe([&]{return render(t.record,0);},0)==t.original,"buy footer source packet changed");
  check(frames.observe([&]{return render(t.record,1);},0)==t.original,"sell footer source packet changed");
 }
 for(unsigned record=1;record<=2;++record)
  check(frames.observe([&]{return render_text(record);},6)==old_text[record-1],"cached footer source packet changed");
 frames.check_inactive_and_movie(cases, render);
 std::cout<<"PASS: original packet bytes, cached text/cache-miss observations, full-width footer background and both cached labels, mode/caller/frame/movie guards\n";
}
} // namespace footer_packets

namespace highlight_packets {
void run(const std::vector<std::uint8_t> &elf) {
 auto&p=at1_widescreen::session();std::string error;check(p.bind_cold_boot(elf,error),error.c_str());check(p.begin_frame(1),"frame");
 constexpr unsigned owner=0x1b00000,base=0x429510+72*48;
 const auto render_shop_list = [](unsigned record, unsigned mode, unsigned fault=0) {
  return render_shop_panel(false, record, mode, fault);
 };
 const auto consume=[&](unsigned i){return p.consume_shop_row(base+i*48,(1728+20)*16,(1824+30+24+54*i)*16,271*16,44*16);};
 for(unsigned mode=0;mode<2;++mode)for(unsigned i=0;i<5;++i){p.begin_shop_capture(owner);render_shop_list(72+i,mode);check(consume(i),"all nine original transformed rectangle pairs");check(p.consume_shop_draw(owner,i),"selected row draw proof");check(!p.consume_shop_draw(owner,i),"once-only draw");}
 p.begin_shop_capture(owner);render_shop_list(72,0);p.consume_party_grid(0,0);check(consume(0),"unrelated party reset cannot revoke Shop");check(p.consume_shop_draw(owner,0),"independent capture completion");
 p.begin_shop_capture(owner);render_shop_list(72,0);render_shop_list(72,0);check(!consume(0),"duplicate producers refuse");render_shop_list(72,0);check(!consume(0),"sticky failure");check(!p.consume_shop_draw(owner,0),"failed draw stays closed");
 p.begin_shop_capture(owner);render_shop_list(72,0);check(!consume(1),"descriptor mismatch");
 p.begin_shop_capture(owner);render_shop_list(72,0);render_shop_list(73,0);check(!consume(1),"interleaved row endpoints refuse");
 p.begin_shop_capture(owner+16);render_shop_list(72,0);check(!consume(0),"another owner refuses");
 p.begin_shop_capture(owner);omit_center=true;render_shop_list(72,0);omit_center=false;check(!consume(0),"missing centre packet refuses");
 p.begin_shop_capture(owner);render_shop_list(72,0);check(!p.consume_shop_row(base,65535,0,271*16,44*16),"overflow bounds refuse");
 p.begin_shop_capture(owner);render_shop_list(72,0,2);check(!consume(0),"unproved caller refuses");
 p.begin_shop_capture(owner);render_shop_list(72,0);check(consume(0),"first row");render_shop_list(73,0);check(consume(1),"second row");check(!p.consume_shop_draw(owner,0),"exact single selected highlight");
 p.begin_shop_capture(owner);render_shop_list(72,0);check(p.begin_frame(2),"new epoch");check(!consume(0),"previous frame refuses");
 p.begin_shop_capture(owner);render_shop_list(72,0);p.movie_packet();check(!consume(0),"mixed movie refuses");
 std::cout<<"PASS: actual Shop nine-patch endpoints all5rows/buy/sell, once-only draw, duplicates/interleave/caller/frame/movie/sticky failures\n";
}
} // namespace highlight_packets

int main(int argc, char **argv) {
    try {
        check(argc == 2 || argc == 3, "expected retail ELF and optional packet scenario");
        const auto elf = fixture::load_retail_ram(argv[1]);
        const std::string_view scenario = argc == 3 ? argv[2] : "list";
        if (scenario == "list") check_panels(elf, false);
        else if (scenario == "preview") check_panels(elf, true);
        else if (scenario == "footer") footer_packets::run(elf);
        else if (scenario == "highlight") highlight_packets::run(elf);
        else throw std::runtime_error("unknown packet scenario");
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
