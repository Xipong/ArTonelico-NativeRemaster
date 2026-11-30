"""Original DMA/ingress/GIF/GS ownership -> source-only batch marker (no renderer enable)."""
import os
import subprocess

from rendering.effects.test_battle_hse_gif import FLAGS, RT, source, scope


def test_q38_exact_original_tag_transport(tmp_path):
    code = source().replace('int main(int argc,char **argv){try{', 'int hse_fixture_main(int argc,char **argv){try{', 1)
    at = code.rindex('}catch(const std::exception')
    code = code[:at] + 'return 0;\n' + code[at:]
    seam = 'void draw(const State &s,const Vertex *vertices,int needed) {\n'
    assert code.count(seam) == 1
    code = code.replace(seam, 'void q38_record(const State &,const Vertex *,int);\n'+seam+
                        '    if ((s.prim&7u)==6) q38_record(s,vertices,needed);\n', 1)
    gpu = (RT/'src/gs/gpu/gpu.cpp').read_text()
    hw = (RT/'src/gs/gpu/hwdraw.hpp').read_text()
    code += r'''
namespace ps2::gs::gpu {
namespace hw {
struct FringeCandidate {struct {bool ready=false;} current;};
struct SceneFringe {unsigned neighbour;FringeCandidate candidate;};
''' + scope(hw, 'inline bool fringe_neighbour_sprite(') + r'''
}
constexpr unsigned kPrimWords=28,kSetupWords=40;
''' + scope(gpu, 'struct BatchFringe {') + r''';
struct Shapes : std::vector<std::uint32_t> {
    void append(const std::uint32_t *r,std::size_t n){insert(end(),r,r+n);}
};
struct Batch { Shapes prims; std::vector<std::uint32_t> setups=std::vector<std::uint32_t>(40); BatchFringe fringe; };
Batch q38_open;
std::vector<unsigned> q38_records;
''' + '\n'.join(scope(gpu, s) for s in ('static void append_batch_shape(',
    'static const BatchFringe *planned_batch_marker(', 'static const hw::SceneFringe *planned_batch_fringe(')) + r'''
void q38_record(const State &s,const Vertex *v,int count) {
    const auto *nearest=q38_source::neighbour(s,v,count);
    q38_open.setups[14]=unsigned(s.ctx[0].tex0>>20)&63u;
    unsigned rec[28]{};rec[1]=0x101u;rec[4]=v[0].x;rec[5]=v[0].y;rec[6]=v[1].x;rec[7]=v[1].y;
    append_batch_shape(q38_open,rec,nullptr,nearest);
    q38_records.push_back(v[1].x);
}
}
namespace {
using namespace ps2;
namespace q38=q38_source;
std::array<std::uint8_t,q38::size> q38_packet() {
    std::array<std::uint32_t,28> words{};
    const std::uint64_t prefix[]={q38::tag,q38::regs};std::memcpy(words.data(),prefix,16);
    for(unsigned i=4;i<8;++i)words[i]=128;
    words[8]=0x22410400;words[9]=0x20057c66;
    words[12]=80;words[13]=192;words[16]=26900;words[17]=30200;words[18]=800u<<4;words[19]=255u<<4;
    words[20]=176;words[21]=288;words[24]=28600;words[25]=32500;words[26]=800u<<4;words[27]=255u<<4;
    std::array<std::uint8_t,q38::size> packet{};std::memcpy(packet.data(),words.data(),packet.size());return packet;
}
enum Fault {OK,Lane,ChangedBytes,WrongBank,Held,Split,Reset,Replay,StateDrift};
void q38_case(unsigned mode,unsigned bank,Fault fault) {
    using namespace ps2::gs::gpu;
    fresh(mode);q38::invalidate();q38::pending={};q38_open={};q38_records.clear();
    gs::g_state.prmodecont=1;
    auto &ctx=gs::g_state.ctx[0];ctx.xyoffset=0x720000006c00ull;ctx.frame=0x10a008c;ctx.scissor=0x1bf0000027f0000ull;
    if(fault==StateDrift)ctx.scissor|=1;
    const auto packet=q38_packet();const unsigned dma_bank=fault==WrongBank?(bank^8192u):bank;
    // A byte-identical earlier draw is NOT a match for the sealed second offset.
    for(unsigned i=0;i<2;++i)std::memcpy(g_spr+dma_bank+i*q38::size,packet.data(),packet.size());
    scratch_revision::written(dma_bank,2*q38::size);
    auto &p=q38::pending;p.receipt.packet=packet;p.receipt.bank=bank;p.receipt.at=bank+q38::size;
    p.receipt.epoch=q38::epoch.load();p.receipt.invocation=1;p.receipt.ordinal=2;
    check(p.revisions.capture(bank+q38::size));
    if(fault==Lane)scratch_revision::written(bank+q38::size+40,8); // same bytes, disqualifying rewrite
    if(fault==ChangedBytes)g_spr[bank+q38::size+60]^=1; // reserved UV bits; still one canonical sprite
    if(fault==Held)mask(mode,true);
    const unsigned n=fault==Split?q38::qwords+3:2*q38::qwords;
    dma_fixture::deliver(2,0x80000000u|dma_bank,n);
    check(!q38::pending.receipt.invocation);
    if(fault==Replay){
        auto &msgs=mode==2?gs::queue::ingress_messages:gs::queue::render_messages;
        check(msgs.size()==1 && msgs.front().bytes.size()==2*q38::size+sizeof(q38::Receipt));
        msgs.push_back(msgs.front());
    }
    if(fault==Reset)gif::reset();
    flush();
    if(fault==Held){
        check(q38_records.empty());
        mask(mode,false);flush();check(q38_records.size()==1); // one canonical packet per unmask
        mask(mode,true);mask(mode,false);flush();
    }
    if(fault==Split){gif::transfer(3,g_spr+dma_bank+n*16,2*q38::qwords-n);flush();}
    const bool admitted=fault==OK||fault==Replay;
    check(q38_records.size()==(fault==Replay?4u:2u));
    check(q38_open.fringe.present==admitted && !q38_open.fringe.refused);
    if(admitted){
        auto nprims=unsigned(q38_records.size());
        const auto *mark=planned_batch_marker(q38_open,nprims,40,nprims,~0u);
        check(mark && mark->scene.neighbour==1 && mark->source.ordinal==2 && mark->source.bank==bank);
        check(!planned_batch_fringe(q38_open,nprims,40,nprims,~0u)); // no material authority
        check(!planned_batch_marker(q38_open,nprims,40,nprims,13u)); // unmapped rewrite
        q38_open.prims[28+1]^=0x100u; // still a sprite; never normalize away its exact flags
        check(!planned_batch_marker(q38_open,nprims,40,nprims,~0u));
        q38_open.prims[28+1]^=0x100u;
        q38_open.prims[28+27]^=1;
        check(!planned_batch_marker(q38_open,nprims,40,nprims,~0u));
        q38_open.prims[28+27]^=1;
        q38::invalidate();check(!planned_batch_marker(q38_open,nprims,40,nprims,~0u));
    }
}
}
int main(){try{
    unsigned n=0;
    for(unsigned mode=0;mode<3;++mode)for(unsigned bank:{0u,8192u})
        for(auto f:{OK,Lane,ChangedBytes,WrongBank,Held,Split,Reset,Replay,StateDrift}) {
            if(!mode&&(f==Reset||f==Replay))continue;
            try {q38_case(mode,bank,f);++n;}
            catch(const std::exception&e){throw std::runtime_error("mode="+std::to_string(mode)+" bank="+std::to_string(bank)+" fault="+std::to_string(f)+" "+e.what());}
        }
    std::cout<<"PASS Q38 source marker cases="<<n<<" checks="<<checks<<"; actual DMA/GIF/GS assembly and batch append; source-only never draws\n";
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}
'''
    unit, exe = tmp_path/'source.cpp', tmp_path/'source'
    unit.write_text(code)
    subprocess.run(['g++', *FLAGS, str(unit), '-o', str(exe)], check=True, timeout=120)
    subprocess.run([str(exe)], check=True, timeout=30,
                   env={**os.environ, 'ASAN_OPTIONS': 'detect_leaks=0:halt_on_error=1'})
