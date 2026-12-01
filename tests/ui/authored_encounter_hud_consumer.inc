// Re-use the production transport harness; fixture bytes are emitted by the
// two real retail AOT producer legs in test_authored_encounter_hud.py.
int main(int argc,char **argv) {
    using namespace ps2;
    check(argc==2);
    std::ifstream stream(argv[1],std::ios::binary);
    unsigned checked=0;
    for (const unsigned expected:{2u,3u}) {
        unsigned count=0;
        stream.read(reinterpret_cast<char *>(&count),sizeof count);
        check(stream && count==expected);
        std::vector<std::uint8_t> retail(count*80), native(count*80);
        stream.read(reinterpret_cast<char *>(retail.data()),retail.size());
        stream.read(reinterpret_cast<char *>(native.data()),native.size());
        std::vector<::at1::hud_packets::Vertex> marks(2*count);
        stream.read(reinterpret_cast<char *>(marks.data()),marks.size()*sizeof(marks[0]));
        check(bool(stream));
        for (const unsigned mode:{0u,1u,2u}) {
            auto run=[&](const auto &packets,unsigned draws,bool marked=false) {
                fresh(mode);
                gs::g_primitives=0;gs::g_setup_generation=0;
                gs::g_state.ctx[0].frame=gs::g_state.ctx[1].frame=0x10a0000;
                gs::g_state.ctx[0].native_color=gs::g_state.ctx[1].native_color=0x123001u;
                std::fill_n(gs::g_writes,128,0u);gs::clut_calls.clear();
                scratch_revision::written(0,packets.size());
                std::memcpy(g_spr,packets.data(),packets.size());
                if(marked) {
                    namespace tags=::at1::hud_packets;
                    tags::enabled=true;
                    for(auto v:marks) {
                        v.epoch=tags::epoch.load(); // independent replay lifetime
                        check(tags::stage(v,scratch_revision::snapshot80(v.offset/80*80)));
                    }
                }
                dma_fixture::g_ch[2].chcr=1;
                dma_fixture::deliver(2,0x80000000u,packets.size()/16);
                flush();
                check(gs::g_primitives==draws && gs::clut_calls.size()==count);
                check(gs::g_writes[5]==count+draws && gs::g_writes[13]==count-draws);
                namespace carry=::at1::encounter_hud_carry;
                const auto encounter_retired=carry::retirements.take(marks.front().frame);
                check(encounter_retired.count==(marked ? count : 0));
                check(encounter_retired.target.color_resource==(marked ? 0x123001u : 0u));
                auto state=gs::g_state;
                auto clut=gs::clut_calls;
                const auto setup=gs::g_setup_generation;
                // A subsequent original sprite is not suppressed and still
                // gets its CLUT/register work and one actual raster kick.
                scratch_revision::written(0,80);
                std::memcpy(g_spr,retail.data(),80);
                dma_fixture::deliver(2,0x80000000u,5);
                flush();
                check(gs::g_primitives==draws+1 && gs::clut_calls.size()==count+1);
                std::array<std::uint64_t,128> writes{};
                std::copy_n(gs::g_writes,128,writes.begin());writes[5]+=writes[13];writes[13]=0;
                return std::tuple{state,clut,setup,writes};
            };
            const auto [a,ac,ag,aw]=run(retail,count);
            const auto [b,bc,bg,bw]=run(native,0,true);
            (void)run(native,0); // an unmarked but byte-identical XYZ3 cannot claim QA credit
            check(ac==bc && ag==bg && aw==bw && a.prim==b.prim && a.count==b.count &&
                  a.rgbaq==b.rgbaq && a.uv==b.uv && a.ctx[0].tex0==b.ctx[0].tex0);
            for(unsigned j=0;j<2;++j) {
                const auto &old=a.queue[j], &now=b.queue[j];
                check(old.x==now.x && old.y==now.y && old.z==now.z && old.u==now.u && old.v==now.v &&
                      old.r==now.r && old.g==now.g && old.b==now.b && old.a==now.a);
            }
            ++checked;
        }
    }
    check(stream.peek()==std::char_traits<char>::eof());
    std::cout<<"PASS retail DMA/GIF/GS ("<<checked<<" pairs): encounter kicks retired, CLUT requests and final vertex state preserved\n";
}
