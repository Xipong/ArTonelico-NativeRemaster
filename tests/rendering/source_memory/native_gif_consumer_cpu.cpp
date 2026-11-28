#include "at1_native_packets.hpp"
#include "at1_backdrop.hpp"
#include "at1_scene_capture.hpp"
#include "at1_qmap_motion.hpp"
#include "ps2/cpu.hpp"
#include <array>
#include <cstring>
#include <iostream>
#include <tuple>
#include <stdexcept>
using ps2::Reg128;
using ps2::load;
namespace at1_geometry=ps2::at1_geometry;
namespace at1_scene_capture=ps2::at1_scene_capture;
namespace at1_backdrop=ps2::at1_backdrop;
namespace at1_qmap_atlas=ps2::at1_qmap_atlas;
namespace atlas_dma=ps2::atlas_dma;
namespace motion_ingress=ps2::motion_ingress;
namespace gs {
struct {std::uint64_t fog{};} g_state;
[[noreturn]] void write_packed_run(const std::uint8_t *,unsigned,std::uint64_t,unsigned,unsigned){std::abort();}
[[noreturn]] void write_field_fan(const std::uint8_t *,unsigned,bool,const at1_backdrop::field_motion::Tag &){std::abort();}
[[noreturn]] void write_backdrop_fan(const std::uint8_t *){std::abort();}
}
/* ACTUAL_WALK */
struct Record {
    unsigned tags=0, images=0, packed_count=0;
    std::vector<std::pair<unsigned,std::uint64_t>> writes;
    bool operator==(const Record&)const=default;
};
struct Original {
    Record result;
    int path=3;
    void tag(const Path&,const Reg128&){++result.tags;}
    void reglist(unsigned reg,std::uint64_t value){result.writes.emplace_back(reg,value);}
    static bool runs(std::uint64_t,unsigned){return false;}
    void packed(unsigned reg,const Reg128&q){++result.packed_count;reglist(reg,q.d[0]);}
    void packed_run(const std::uint8_t*,unsigned,std::uint64_t,unsigned,unsigned){throw std::runtime_error("unexpected run");}
    void image(const std::uint8_t*,unsigned n){result.images+=n;}
};
struct Native:Original { const std::uint8_t *native_batch=nullptr; std::span<const at1::native_packets::Claim> native_claims{};const void *scene_claim=nullptr;at1::hud_packets::Walker hud{};/* ACTUAL_CLAIM */};
Native* current=nullptr;
unsigned accepted=0, attempts=0, invalidations=0;
bool reject=false;
void invalidate_pending(){++invalidations;}
bool accept_packet(std::uint64_t,std::span<const std::uint8_t> bytes){
    ++attempts;
    if(reject)return false;
    // Controlled raster/retirement boundary: replay exact descriptors into the
    // same recording owner. Pixel correctness has a separate GPU oracle.
    std::array<std::uint64_t,10> q{};std::memcpy(q.data(),bytes.data(),80);
    for(unsigned i=0;i<8;++i)current->reglist((q[1]>>(i*4))&15,q[i+2]);
    ++accepted;return true;
}
auto path_state(const Path&p){return std::tuple(p.active,p.nloop,p.loop,p.nreg,p.reg,p.flg,p.regs,p.eop,p.address_data);}
int main(){try{
    using namespace at1::native_ui::packet_consumer;
    consume.store(::accept_packet);invalidate_claims.store(invalidate_pending);
    unsigned checks=0,cases=0;
    auto check=[&](bool b){++checks;if(!b)throw std::runtime_error("check "+std::to_string(checks)+" case "+std::to_string(cases));};
    std::array<std::uint64_t,30> stream{};
    for(unsigned seed=0;seed<64;++seed){
        for(unsigned packet=0;packet<3;++packet){
            auto*q=stream.data()+10*packet;q[0]=0x8400000000008001ull;q[1]=0xf5353160ull;
            for(unsigned i=2;i<10;++i)q[i]=std::uint64_t(seed+1)*0x1342789abcull+i+packet;
        }
        // Every qword split, including splits through tag/body and between
        // packets; only packets wholly in a single transfer may be consumed.
        for(unsigned split=0;split<=15;++split)for(unsigned mode=0;mode<5;++mode){
            ++cases;const auto*data=reinterpret_cast<const std::uint8_t*>(stream.data());
            Original old;Native next;Path a{},b{};current=&next;
            const at1::native_packets::Claim claim{1,80,5};next.native_batch=data;next.native_claims={&claim,1};
            next.path=mode==2?1:mode==3?2:3;reject=mode==1;
            consume.store(mode==4?nullptr : ::accept_packet);
            const auto previous=accepted;
            walk(a,data,split,old);walk(b,data,split,next);
            walk(a,data+split*16,15-split,old);walk(b,data+split*16,15-split,next);
            check(old.result==next.result);check(path_state(a)==path_state(b));
            check(accepted-previous==(mode==0?((split<=5 || split>=10)?1u:0u):0u));
        }
    }
    // A syntactically similar tag is not an authenticated caption packet.
    consume.store(::accept_packet);reject=false;
    for(unsigned bit=0;bit<128;++bit){
        ++cases;auto words=stream;words[bit/64]^=1ull<<(bit%64);
        Original old;Native next;Path a{},b{};current=&next;
        const auto previous=attempts;auto*data=reinterpret_cast<const std::uint8_t*>(words.data());
        const at1::native_packets::Claim claim{1,0,5};next.native_batch=data;next.native_claims={&claim,1};walk(a,data,5,old);walk(b,data,5,next);
        check(old.result==next.result);check(path_state(a)==path_state(b));check(attempts==previous);
    }
    check(invalidations>0);consume.store(nullptr);invalidate_claims.store(nullptr);
    std::cout<<"PASS "<<checks<<" checks, "<<cases<<" cases; actual GIF walker, exact fallback/Path state; exact PATH3 fallback\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
