// Additional exact retail contexts; uses the real measure/control AOT slices.
// Producer-chain witness is enabled only by the focused prompt runner.
#include "../upstream/runtime/host/desktop_pointer.hpp"
#ifdef AT1_PROMPT_SOURCE_WITNESS
void prompt_source_witness(Cpu &, unsigned);
#endif
void native_input_prompt_context_checks(Cpu &c) {
    namespace ip=ps2::at1_input_prompts;
    struct Row { unsigned source,size,producer; const char *name; };
    const Row rows[]={{0xa36928,71,0x2cd138,"help-pages"},{0xa36970,71,0x2cd3f0,"settings-exit"},
        {0xa3c810,71,0x2dc15c,"shop-buy"},{0xa3c868,71,0x2dcb0c,"shop-sell"},
        {0xa41608,29,0x30ead4,"equipment-select"},{0xa2d550,71,0x2c8680,"formation-swap"},
        {0xa3b620,71,0x2d6b38,"album-music"},{0xa3b8d0,71,0x2d6ef4,"album-movie"},
        {0xa5f980,37,0x312ef0,"craft-recipe"},{0xa5fa18,33,0x31438c,"craft-quantity"}};
    constexpr unsigned context=0x1740000,consumed=0x1760000,copy=0x1770000;
    std::array<ip::Label,2> keys{{{ip::Mark::keycap,"ENTER"},{ip::Mark::keycap,"ESC"}}};
    for(auto row:rows) {
#ifdef AT1_PROMPT_SOURCE_WITNESS
        prompt_source_witness(c,row.source);
#endif
        const std::vector<unsigned char> original(g_ram+row.source,g_ram+row.source+row.size);
        ip::publish_bindings(keys);ip::accepted_input(ip::Device::keyboard_mouse);
        auto layouts=ip::counters().layouts;
        fresh(c,row.source);c.r[4].w[0]=object_address;call_native(c,0x132af0);
        check(ip::counters().layouts==layouts+1,"new source missing native measure scope");
        const std::vector<unsigned char> geometry(g_ram+object_address+48,g_ram+object_address+174);
        std::copy(original.begin(),original.end(),g_ram+copy);
        fresh(c,copy);c.r[4].w[0]=object_address;layouts=ip::counters().layouts;call_native(c,0x132af0);
        check(ip::counters().layouts==layouts && std::equal(geometry.begin(),geometry.end(),g_ram+object_address+48),"unknown alias admitted or native measure geometry changed");
        fresh(c,row.source);c.r[4].w[0]=object_address;call_native(c,0x132af0);
        auto begin=[&](unsigned identity=0){baseline(c);c.r[5].w[0]=object_address;ip::observe(c,0x13233c,identity?identity:row.source);c.r[29].w[0]-=2160;};
        auto end=[&]{c.r[16].w[0]=object_address;ip::observe(c,0x1324fc);};
        auto draw_pointer=row.source;
        auto draw_bytes=original;
        auto token=[&](unsigned id){
            const std::string tag="IM0"+std::to_string(id);
            auto p=std::search(draw_bytes.begin(),draw_bytes.end(),tag.begin(),tag.end());
            check(p!=draw_bytes.end(),"context token missing");return draw_pointer+unsigned(p-draw_bytes.begin());
        };
        auto prepare=[&](unsigned id){
            std::fill(g_ram+context,g_ram+context+2200,0);st32(context+36,token(id));
            st16(context+60,100);st16(context+62,100);st32(context+48,7);st32(context+52,2);
            st16(object_address+26,16);st16(object_address+28,8);
            st32(packet_context,packets);st32(packet_context+4,packets);st32(packet_context+48,0);st32(0xc265dc,128);
            st64(0xa7a778,0x1234567887654321ull);st32(0xa7a798,0x11223344);
        };
        auto draw=[&](unsigned id){
            prepare(id);c.r[4].d[0]=packet_context;c.r[5].d[0]=context;c.r[6].d[0]=object_address;c.r[7].d[0]=consumed;c.r[8].d[0]=0;
            native_prompt_capture::spans.clear();
            auto before=ip::counters().replacements;call_native(c,0x133128);
            if(ip::counters().replacements!=before+1)throw std::runtime_error(std::string("additional certified prompt kept old sprite: ")+row.name+" id="+std::to_string(id)+" layouts="+std::to_string(ip::counters().layouts)+" refused="+std::to_string(ip::counters().refused)+" advance="+std::to_string(ld32(context+16))+" consumed="+std::to_string(ld32(consumed))+" packet="+std::to_string(ld32(packet_context)-packets)+" token="+std::to_string(ld32(context+36)));
            check(ld32(context+16)==336 && ld32(context+48)==7 && ld32(context+52)==2 && ld32(consumed)==4,"additional prompt extent/count/consume drift");
            check(ld64(0xa7a778)==0x1234567887654321ull,"prompt native color restoration drift");
            check(!native_prompt_capture::spans.empty(),"context native rectangles missing");
            for(const auto &span:native_prompt_capture::spans){
                check(span[3]==0x80ffffffu && span[7]==0x80ffffffu,"context alpha changed");
                check(span[2]==0x11223344 && span[6]==0x11223344,"context Z changed");
            }
            return native_prompt_capture::spans;
        };
        auto leaf=[&](unsigned id){
            prepare(id);c.r[17].w[0]=context;c.r[20].w[0]=object_address;c.r[23].w[0]=ld32(0x58dfc8+id*4);c.r[22].w[0]=packet_context;
            c.r[29].w[0]-=336;c.r[19].w[0]=0;c.r[21].w[0]=320;c.r[18].w[0]=352;c.r[2].d[0]=0x80000000;
        };
        auto refuse=[&]{
            auto before=c;auto replacements=ip::counters().replacements;
            const std::vector<unsigned char> queue(g_ram+packet_context,g_ram+packet_context+64),packet(g_ram+packets,g_ram+packets+8192);
            check(!ip::observe(c,0x133400) && !std::memcmp(&before,&c,sizeof c) && ip::counters().replacements==replacements &&
                std::equal(queue.begin(),queue.end(),g_ram+packet_context) && std::equal(packet.begin(),packet.end(),g_ram+packets),"unsupported context/device/icon/descriptor mutated native continuation");
            c.r[29].w[0]+=336;
        };
        std::vector<unsigned> ids;
        for(unsigned id:{0u,1u}){const std::string tag="IM0"+std::to_string(id);if(std::search(original.begin(),original.end(),tag.begin(),tag.end())!=original.end())ids.push_back(id);}
        for(auto id:ids) {
            keys={{{ip::Mark::keycap,"ENTER"},{ip::Mark::keycap,"ESC"}}};ip::publish_bindings(keys);ip::accepted_input(ip::Device::keyboard_mouse);
            begin();auto keyboard=draw(id);ip::accepted_input(ip::Device::playstation);check(draw(id)==keyboard,"new context snapshot was not frozen");end();
            begin();auto ps=draw(id);end();check(ps!=keyboard,"new context PS glyph missing");
            ip::accepted_input(ip::Device::xbox);begin();auto xbox=draw(id);end();check(xbox!=keyboard && xbox!=ps,"new context Xbox glyph missing");
            keys={{{ip::Mark::keycap,"PGDN"},{ip::Mark::keycap,"CAPS"}}};ip::publish_bindings(keys);ip::accepted_input(ip::Device::keyboard_mouse);
            begin();auto remap=draw(id);end();check(remap!=keyboard,"new context key remap stayed stale");
            if(row.source==0xa36970 && id==1) {
                auto &navigation=desktop_input::keyboard_navigation();
                auto &frames=::at1::hud_source::frame_provider;
                const auto saved=frames.exchange(+[]()->std::uint64_t{return 101;});
                navigation.publish(100,7);
                begin();check(draw(id)==keyboard,"settings footer did not display Escape under its visible lease");
                navigation.revoke();
                check(draw(id)==keyboard,"settings footer legend changed within its existing draw");end();
                begin();check(draw(id)==remap,"retired settings menu still advertised Escape");end();
                frames.store(saved);
            }
            ip::accepted_input(ip::Device::unknown_pad);begin();leaf(id);refuse();end();
            keys[id]={};ip::publish_bindings(keys);ip::accepted_input(ip::Device::keyboard_mouse);begin();leaf(id);refuse();end();
            keys={{{ip::Mark::keycap,"ENTER"},{ip::Mark::keycap,"ESC"}}};ip::publish_bindings(keys);
            begin();leaf(id);c.r[23].w[0]^=4;refuse();end();
            // Scope lifecycle: the same leaf after end must remain native.
            begin();end();leaf(id);refuse();
        }
        // Native selection/page sprites are never keyboard legends.
        for(unsigned id:{4u,5u,6u}) {
            const std::string tag="IM0"+std::to_string(id);
            if(std::search(original.begin(),original.end(),tag.begin(),tag.end())==original.end())continue;
            begin();leaf(id);refuse();end();
        }
        // Exact identity, source bytes, source producer, GP and source-specific
        // token order are independently mandatory, even for source-owned copies.
        for(unsigned negative=0;negative<8;++negative) {
            std::copy(original.begin(),original.end(),g_ram+copy);st32(object_address,negative==4 || negative>=6?copy:negative==5?0xa5fa88:row.source);
            baseline(c);c.r[5].w[0]=object_address;auto byte=ld8(row.source);auto word=ld32(row.producer);
            if(negative==1)st8(row.source,byte^1);
            if(negative==2)st32(row.producer,word^1);
            if(negative==3)c.r[28].w[0]^=4;
            if(negative==4)st8(copy+(token(ids.front())-row.source)+3,'9');
            if(negative==6)st8(copy+(token(1)-row.source)+3,'0'); // wrong order/multiplicity or invented confirm
            if(negative==7)st8(copy+(token(1)-row.source),0); // missing back
            auto count=ip::counters().layouts;ip::observe(c,0x13233c,negative==0?copy:negative==5?0xa5fa88:row.source);
            check(ip::counters().layouts==count,"new context identity/source/producer/GP/layout refusal missing");
            st8(row.source,byte);st32(row.producer,word);
        }
        st32(object_address,row.source);
        // A source draw remains ordered even with an exhausted guest bank.
        begin();leaf(ids.front());st32(packet_context+48,511);
        native_prompt_capture::spans.clear();
        check(ip::observe(c,0x133400) && c.pc==0x13342c && !native_prompt_capture::spans.empty(),"new context native publication missing");
        c.r[29].w[0]+=336;end();
        check(std::equal(geometry.begin(),geometry.end(),g_ram+object_address+48) && std::equal(original.begin(),original.end(),g_ram+row.source),"new context altered native geometry/source");
        // Only the two newly admitted help/settings sources are in the approved
        // 263-row translation catalog. Exercise its REAL source-identity query,
        // target token, native control draw and reverse-order scope restoration.
        auto target=std::find_if(ui::state.targets.begin(),ui::state.targets.end(),[&](auto &t){return t.source==row.source;});
        if(target!=ui::state.targets.end()) {
            fresh(c,row.source);ui::state.mode=Mode::present;baseline(c);c.r[5].w[0]=object_address;
            ui::observe(c,0x13233c);auto identity=ui::prompt_source_identity(c,0x13233c);
            check(identity==row.source && ld32(object_address)==target->pointer,"additional translated source identity missing");
            ip::observe(c,0x13233c,identity);c.r[29].w[0]-=2160;
            draw_pointer=target->pointer;draw_bytes=target->target;draw(1);end();ui::observe(c,0x1324fc);
            check(ld32(object_address)==row.source,"additional translated source not restored");ui::state.mode=Mode::observe_only;
        }
        std::cout<<"PROMPT_CONTEXT "<<row.name<<" native_measure_draw=PASS supported_actions="<<ids.size()<<" keyboard_remap_PS_Xbox=PASS unknown_refusals=PASS native_selection_identity=PASS ordered_draw=PASS translated_scope="<<(target!=ui::state.targets.end()?"PASS":"not_in_catalog")<<"\n";
    }
}
