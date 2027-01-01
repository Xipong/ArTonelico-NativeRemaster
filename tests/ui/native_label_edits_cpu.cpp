#include "../native_ink_reference.hpp"
// Source-owning label entry, byte-preserving guest memory, controlled host font.
#include "../native_ui_text_fixture.hpp"
#include <iostream>

#include "../fixtures/ee_ram_only.hpp"
#include "../input/selector_inputs.hpp"
namespace ps2 {
namespace at1_text { char32_t translated_glyph_scalar(std::uint16_t n) {
    if(n==0xf040)return U' ';
    if(n>=0xf100 && n<0xf160)return U'Ѐ'+(n-0xf100);
    return n==0x8260 ? U'A' : 0;
}
std::uint16_t translated_glyph_cp932(char32_t c) {
    if(c>=U'Ѐ' && c<U'Ѡ')return std::uint16_t(0xf100+(c-U'Ѐ'));
    return c==U'A' ? 0x8260 : c==U' ' ? 0xf040 : c==U'…' ? 0xf0a0 : 0;
}
}
}
using namespace ps2;
namespace labels=ps2::at1_ui_text;
namespace ui=at1::native_ui;
void check(bool ok,const char *message){if(!ok)throw std::runtime_error(message);}
template<class F> void owned_failure(F &&draw,const char *message) {
    bool refused=false;
    try { draw(); } catch(const std::exception &) { refused=true; }
    check(refused,message);
}
unsigned submitted{};
ui::Canvas captured;
std::shared_ptr<const ui::InkGeometry> submitted_ink;
std::u32string drawn;
bool reject_submit=false, allocation_font=false, allocation_submit=false;
bool submit(ui::Canvas canvas){
    ++submitted;
    if(allocation_submit)throw std::bad_alloc();
    submitted_ink=canvas.ink;
    captured=ink_reference::raster(canvas);return !reject_submit && ui::valid(canvas);
}
bool glyph(char32_t cp,ui::LabelGlyph &out) {
    if(allocation_font)throw std::bad_alloc();
    if(cp==U'猫') return false; // missing in controlled face, not a parser error
    drawn.push_back(cp);
    auto tile=std::make_shared<ui::HighGlyph>();
    if(cp!=U'゙' && cp!=U'゚') { // valid outline metrics but no ink in this controlled face
        for(unsigned y=12;y<76;++y)std::fill_n(tile->begin()+y*48+2,18,0xff);
    }
    if(cp==U'゚') { // ink at one source sample that misses the destination grid
        (*tile)[13*48+2]=1;
        out={tile,{4,13,5,14},53,76};return true;
    }
    out={tile,ui::high_ink_bounds(*tile),53,76};return true;
}
int main() {try {
    // The same selected-user-data lookup and startup function as PLAYER.
    check(!std::filesystem::exists("native-labels.at1text"),"requires empty test CWD");
    const auto write=[](std::string_view data) {
        std::ofstream out("native-labels.at1text",std::ios::binary|std::ios::trunc); out<<data;
        check(bool(out),"write fixture");
    };
    labels::prepare_label_font();
    check(labels::label_edits.field[0].empty(),"missing edit file should be inert");
    write("\xef\xbb\xbf" "AT1-NATIVE-LABELS-1\r\n# sample\r\nfield.4=А試A\r\nactor.0=ライ\r\n");
    labels::prepare_label_font();
    check(labels::label_edits.field[0]==U"А試A" && labels::label_edits.actor[0]==U"ライ","mixed native UTF-8 lost");
    ui::install(submit,nullptr);labels::label_font=glyph;
    constexpr unsigned sp=0x1800000,w=0x1720000,ctx=0x1710000,o=sp+464,source=0x1750000;
    constexpr labels::MenuLabel menu[]{{source,{0x8140}}};
    constexpr labels::MenuCodepoint codec[]{{0x8140,U'試'}};
    st8(source,0x81);st8(source+1,0x40);
    st16(w+12,15);st32(w+24,source);st32(o,source);
    st64(sp+2216,0x1163f4);st64(sp+2256,0x11907c);st64(sp+2272,0x2bedf4);
    st32(o+8,(1728+180)*16);st32(o+12,(1824+52)*16);
    st8(o+4,16);st8(o+16,64);st8(o+17,32);st8(o+18,16);st8(o+19,96);
    st8(o+30,8);st8(o+31,255);
    st32(ctx,0x1740000);
    const auto run=[&](bool foreign=false) {
        const auto before=submitted;drawn.clear();
        Cpu c{};c.r[4].d[0]=ctx;c.r[5].d[0]=o;c.r[21].d[0]=w;c.r[23].d[0]=ctx;
        c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=sp;c.r[31].d[0]=foreign?0x117644:0x117640;
        const auto initial=c;
        if(reject_submit) {
            owned_failure([&]{labels::draw_menu_label(c,menu,{},{},codec);},
                          "owned field draw silently accepted renderer refusal");
            check(std::memcmp(&c,&initial,sizeof c)==0,"refused field draw changed CPU state");
        } else check(labels::draw_menu_label(c,menu,{},{},codec)==(foreign?0:2),
                     "field draw accepted a foreign source or lost native completion");
        check(submitted==before+!foreign,"field draw submitted more than once");
        check(ld32(ctx)==0x1740000 && !ld32(ctx+48) && ld32(o)==source &&
              ld32(w+24)==source && ld16(source)==0x4081,"guest glyph packets or source rewritten");
        if(!foreign)check(captured.raster_scale==4 && captured.y==54 &&
             std::any_of(captured.rgba.begin(),captured.rgba.end(),[](auto p){return (p>>24)==96;}),
             "native style / opacity changed");
    };
    run();
    check(drawn==U"А試A","edit did not reach actual native label renderer");
    run(true);
    reject_submit=true;
    run();check(drawn==U"А試A","renderer refusal retried the edit");
    reject_submit=false;
    // Once the native owner accepts this source, allocation or publication
    // failure stops the draw without resuming a removed packet producer.
    for(bool font_failure:{false,true}) {
        Cpu c{};c.r[4].d[0]=ctx;c.r[5].d[0]=o;
        c.r[21].d[0]=w;c.r[23].d[0]=ctx;c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=sp;
        c.r[31].d[0]=0x117640;
        const auto initial=c;
        const auto before=submitted;
        allocation_font=font_failure;allocation_submit=!font_failure;
        owned_failure([&]{labels::draw_menu_label(c,menu,{},{},codec);},
                      "owned field draw accepted an allocation failure");
        allocation_font=allocation_submit=false;
        check(submitted==before+!font_failure && std::memcmp(&c,&initial,sizeof c)==0 &&
              ld32(ctx)==0x1740000 && !ld32(ctx+48) && ld32(o)==source &&
              ld32(w+24)==source && ld16(source)==0x4081,
              "allocation-refused edited label changed its source CPU or memory");
    }
    run();check(drawn==U"А試A","allocation refusal discarded the next edited label");
    {
        write("AT1-NATIVE-LABELS-1\nfield.4=Проверка длинной речи\n");
        labels::prepare_label_font();st8(o+30,21);
        run();check(drawn==U"Проверка длинной речи" && captured.width>180 && captured.x+int(captured.width)<=640,
                    "long Cyrillic panel edit did not reach the native painter");
        st32(o+8,(1728+600)*16);
        run();check(drawn.ends_with(U"試") && captured.width<10 && captured.x>=600 &&
                    captured.x+int(captured.width)<=640,
                    "unfit panel edit painted partial text instead of the intact original label");
        st32(o+8,(1728+180)*16);st8(o+30,8);
        write("AT1-NATIVE-LABELS-1\nfield.4=А試A\nactor.0=ライ\n");
        labels::prepare_label_font();
    }
    {
        Cpu c{};c.r[4].d[0]=ctx;c.r[5].d[0]=o;c.r[21].d[0]=w;c.r[23].d[0]=ctx;
        c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=sp;c.r[31].d[0]=0x117640;
        const auto before=submitted;
        labels::label_font=labels::bundled_label_glyph;
        owned_failure([&]{labels::draw_menu_label(c,menu,{},{},codec);},
                      "owned field draw accepted an unavailable font");
        check(submitted==before && c.r[31].d[0]==0x117640,"unavailable font changed the native draw continuation");
        labels::label_font=glyph;
    }
    {
        constexpr unsigned grid=0x1760000,card=grid+16,widget=card+308;
        st64(sp+2256,0x2c09b8);st64(sp+2232,card);st64(sp+2408,grid);
        st64(sp+2464,0x2c18f4);st64(sp+2520,0x2c22d4);st64(sp+2544,0x327d34);
        st8(card+13,1);st32(card+212,0x411020);st32(card+228,192);st32(card+232,94);
        st32(widget+4,0x00090011);st16(widget+12,15);st32(widget+24,source);st32(0x6f2028,source);
        st32(card+52,(1728+180)*16);st32(card+56,(1824+52)*16);
        st32(o+8,(1728+180+17)*16);st32(o+12,(1824+52+9)*16);
        st16(o+22,18*16);st16(o+24,18*16);
        Cpu c{};c.r[4].d[0]=ctx;c.r[5].d[0]=o;c.r[21].d[0]=widget;c.r[23].d[0]=ctx;
        c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=sp;c.r[31].d[0]=0x117640;
        const auto before=submitted;drawn.clear();
        check(labels::draw_menu_label(c,{},{},menu,codec)==2 && drawn==U"ライ" && submitted==before+1,
              "editable actor name did not reach the actual Items native owner");
        check(ld32(ctx)==0x1740000 && ld32(o)==source && ld32(0x6f2028)==source && ld16(source)==0x4081,
              "native actor edit mutated guest name or packet");
        st64(sp+2256,0x11907c);
        st32(o+8,(1728+180)*16);st32(o+12,(1824+52)*16);
    }
    labels::parse_label_edits("AT1-NATIVE-LABELS-1\nfield.4=猫\n");
    run();check(drawn==U"試","missing glyph did not leave original native label");
    labels::parse_label_edits("AT1-NATIVE-LABELS-1\nfield.4=AAAAA\n");
    st8(o+30,4);
    run();check(drawn==U"試","out-of-cell edit did not leave original native label");
    st8(o+30,8);
    labels::parse_label_edits("AT1-NATIVE-LABELS-1\nfield.4=゙\n");
    run();check(drawn==U"゙試","coverage-empty edit did not leave original native label");
    labels::parse_label_edits("AT1-NATIVE-LABELS-1\nfield.4=゚\n");
    run();check(drawn==U"゚試","zero sampled alpha did not leave original native label");
    st8(o+19,0);
    {
        Cpu c{};c.r[4].d[0]=ctx;c.r[5].d[0]=o;c.r[21].d[0]=w;c.r[23].d[0]=ctx;
        c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=sp;c.r[31].d[0]=0x117640;
        const auto before=submitted;drawn.clear();
        check(labels::draw_menu_label(c,menu,{},{},codec)==2 && submitted==before && drawn.empty(),
              "hidden label submitted ink or touched font");
    }
    st8(o+19,96);

    {
        // Original JP bytes recovered from the authenticated AT1UI01 sources
        // and the retail System widget addresses in the AOT fixture.
        constexpr unsigned value=sp+656;
        constexpr labels::MenuLabel system[]{
            {0xa369d0,{0x82a2,0x82c1,0x82d8,0x82f1,0x82c9}},
            {0xa369e0,{0x88ea,0x95b6,0x8e9a,0x82b8,0x82c2}},
            {0xa79578,{0x826e,0x8265,0x8265}},
            {0xa79580,{0x826e,0x826d}},
        };
        constexpr labels::MenuCodepoint off_codec[]{{0x8265,U'Ｆ'},{0x826e,U'Ｏ'}};
        write("AT1-NATIVE-LABELS-1\nsystem.instant=Сразу\nsystem.character-by-character=По буквам\n"
              "system.off=Нет\nsystem.on=Да\n");
        labels::prepare_label_font();
        st16(w+12,16);
        st64(sp+2272,0x11e4e8);st64(sp+2304,0x11e430);st64(sp+2336,0x2cda90);
        st32(value+8,(1728+180)*16);st32(value+12,(1824+52)*16);
        st8(value+4,17);st8(value+16,128);st8(value+17,128);st8(value+18,128);
        st8(value+19,96);st8(value+30,21);st8(value+31,255);
        const auto system_draw=[&](unsigned slot,std::u32string_view expected,bool foreign=false) {
            const auto &row=system[slot];unsigned n=0;
            for(auto p:row.pairs)if(p){st8(row.source+n++,p>>8);st8(row.source+n++,p&255);}
            st8(row.source+n,0);st32(w+24,row.source);st32(value,row.source);
            Cpu c{};c.r[4].d[0]=ctx;c.r[5].d[0]=value;c.r[21].d[0]=w;c.r[23].d[0]=ctx;
            c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=sp;c.r[31].d[0]=0x117640;
            const auto before=submitted;drawn.clear();
            st64(sp+2336,foreign?0x2cda94:0x2cda90);
            check(labels::draw_menu_label(c,{},system,{},off_codec)==(foreign?0:2) &&
                  submitted==before+!foreign && drawn==expected,
                  "wrong System label, duplicate canvas or foreign owner accepted");
            check(ld32(ctx)==0x1740000 && !ld32(ctx+48) && ld32(value)==row.source && ld32(w+24)==row.source,
                  "System edit mutated retail choice or emitted a guest glyph");
            if(!foreign)check(std::abs(2*captured.x+int(captured.width)-360)<=1 &&
                captured.raster_scale==4 && std::any_of(captured.rgba.begin(),captured.rgba.end(),
                    [](auto p){return p==(96u<<24 | 0xffffffu);}), "System centering, font density or tint changed");
        };
        system_draw(0,U"Сразу");system_draw(1,U"По буквам");
        system_draw(2,U"Нет");system_draw(3,U"Да");
        system_draw(2,U"",true);
        labels::parse_label_edits("AT1-NATIVE-LABELS-1\nsystem.off=猫\n");
        system_draw(2,U"ＯＦＦ");
        st16(w+12,15);st32(w+24,source);st64(sp+2272,0x2bedf4);
    }

    {
        // Exact retail saved-return chain and ordinary type-15 row/command.
        constexpr unsigned owner=0x1780000,list=owner+2704,command=list+2288+5*8*2;
        constexpr unsigned name=0x4208d0,quantity=name+48;
        st64(sp+2216,0x116480);st64(sp+2232,list);st64(sp+2280,0x142658);
        st64(sp+2352,0x14278c);st64(sp+2368,owner);st64(sp+2384,0x31ae04);st64(sp+2400,0x2c497c);
        st16(list-12,3);st32(list,0x4207b0);st32(list+12,10);st32(list+16,6);
        st32(list+20,4);st32(list+24,3);st32(list+28,5);st32(list+36,list+2288);st32(list+2144,2);
        st16(command+2,3);st32(command+4,source);
        st32(command+8,0x00010001);st32(command+12,99);
        st32(command+32,0x00020001);st32(command+36,0x433dde80);
        st32(name,0xc265b0);st16(name+4,63);st16(name+12,15);st32(name+24,source);
        st32(quantity,0x40ce90);st16(quantity+4,250);st16(quantity+12,20);st32(quantity+16,99);
        st32(quantity+20,0x433dde80);
        st32(o,source);st8(o+4,16);st16(o+22,288);st16(o+24,288);
        st16(o+174,100);st16(o+176,100);
        st32(o+8,(1728+63)*16);st32(o+12,(1824+19)*16);
        const auto inventory=[&](int expected) {
            Cpu c{};c.r[4].d[0]=ctx;c.r[5].d[0]=o;c.r[21].d[0]=name;c.r[23].d[0]=ctx;
            c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=sp;c.r[31].d[0]=0x117640;
            const auto initial=c;
            drawn.clear();
            if(expected<0) owned_failure([&]{labels::draw_menu_label(c,{},{},{},codec);},
                                         "owned inventory draw accepted a refused paint");
            else check(labels::draw_menu_label(c,{},{},{},codec)==expected,"inventory lane returned wrong outcome");
            if(expected<=0)check(std::memcmp(&c,&initial,sizeof c)==0,"unowned or refused inventory draw changed CPU state");
            check(ld32(ctx)==0x1740000 && ld32(o)==source && ld32(command+4)==source,
                  "inventory name altered guest packet position or command");
        };
        const auto before=submitted;
        const auto refused_before_paint=[&](unsigned addr,unsigned value,const char *message) {
            const auto saved=ld32(addr);st32(addr,value);
            inventory(0);check(submitted==before+2 && drawn.empty(),message);
            st32(addr,saved);
        };
        {
            st32(ctx+48,12);
            inventory(2);check(submitted==before+1 && drawn==U"試" && ld32(ctx+48)==12,
                               "native inventory name depended on the retired packet cursor");
            st32(ctx+48,0);
            reject_submit=true;
            inventory(-1);check(submitted==before+2,"inventory redrew after renderer refused");
            reject_submit=false;
            st64(sp+2400,0x2c4978);
            inventory(0);check(submitted==before+2,"foreign owner accepted");
            st64(sp+2400,0x2c497c);
            st16(command+2,2);
            inventory(0);check(submitted==before+2,"unbound row command accepted");
            st16(command+2,3);st8(source+2,'C');st8(source+3,'R');
            inventory(0);check(submitted==before+2,"formatted name accepted as a literal");
            st16(source+2,0);
            st16(list-12,4);
            inventory(0);check(submitted==before+2,"mode 4 accepted as ordinary field Items");
            st16(list-12,3);st8(0xa76fb2,1);
            inventory(0);check(submitted==before+2,"dirty retail font accepted");
            st8(0xa76fb2,0);
            refused_before_paint(list,0x4207b4,"foreign widget bank reached paint");
            refused_before_paint(list+12,9,"wrong visible-row count reached paint");
            refused_before_paint(list+16,7,"wrong first widget slot reached paint");
            refused_before_paint(list+20,3,"wrong widget stride reached paint");
            refused_before_paint(list+28,3,"old fake command stride reached paint");
            refused_before_paint(list+24,0,"empty command list reached paint");
            refused_before_paint(list+24,2,"selected row past active command list reached paint");
            refused_before_paint(list+24,453,"command count entered the next list member");
            refused_before_paint(list+24,0xffffffff,"wrapped command count reached paint");
            refused_before_paint(list+36,list+2280,"foreign command base reached paint");
            refused_before_paint(list+2144,0xffffffff,"wrapped scroll index reached paint");
            refused_before_paint(o+20,272u<<16,"foreign cell width reached paint");
            refused_before_paint(o+24,272,"foreign cell height reached paint");
            refused_before_paint(o+24,(16u<<16)|288,"tracked glyph run reached fixed-cell paint");
            refused_before_paint(o+172,(99u<<16)|ld16(o+172),"horizontal retail scaling reached fixed-cell paint");
            refused_before_paint(o+176,99,"vertical retail scaling reached fixed-cell paint");
            refused_before_paint(command+8,0x00000001,"absent quantity command reached paint");
            refused_before_paint(command+8,0x00010000,"wrong quantity slot reached paint");
            refused_before_paint(command+12,100,"quantity command/widget disagreement reached paint");
            refused_before_paint(command+12,0xffffffff,"negative quantity reached paint");
            refused_before_paint(quantity+20,0,"quantity tint command/widget disagreement reached paint");
            refused_before_paint(command+32,0x00020000,"wrong quantity tint slot reached paint");
            const auto truncated_list=kRamSize-2288-3*40;
            std::memcpy(g_ram+truncated_list-12,g_ram+list-12,12+2288+3*40);
            st32(truncated_list+36,truncated_list+2288);
            st32(truncated_list+24,4); // chosen row fits; the advertised tail does not
            st64(sp+2232,truncated_list);st64(sp+2368,truncated_list-2704);
            inventory(0);check(submitted==before+2 && drawn.empty(),"truncated active command arena reached paint");
            st64(sp+2232,list);st64(sp+2368,owner);
            st16(quantity+4,90);
            inventory(-1);check(submitted==before+2,"name crossed the stock quantity ink boundary");
            st16(quantity+4,250);
        }
        // The three decimal slots and the gutter belong to the whole list,
        // even while this item has only one digit. Use the same retained
        // row at both ends of the amount range and inspect its submitted ink.
        st32(0x132af0,0x27bdf780);st32(0x13233c,0x27bdf790);
        st32(0x58de80,0x644ef0);st8(0x644ef0,42);
        labels::state.configured=true;labels::state.mode=at1_text::Mode::present;labels::state.font={42};
        labels::state.static_sources={{source,0}};
        check(labels::label_renderer.bind(+[](char32_t ch,ui::HighGlyph &tile,int &advance){
            advance=ch==U' '?24:46;
            if(ch!=U' ')for(int row=12;row<76;++row)std::fill_n(tile.begin()+row*48+2,18,0xff);
            return true;
        },76),"bind inventory test face");
        labels::label_font=labels::bundled_label_glyph;
        const auto translated=[&](std::u32string_view text,unsigned split) {
            labels::Target t;t.source=source;t.original={0x81,0x40,0};
            for(auto ch:text) {
                const auto pair=ch==U' '?0xf040:0xf100+(ch-U'Ѐ');
                t.ordinary.push_back(t.target.size());
                t.target.insert(t.target.end(),{std::uint8_t(pair>>8),std::uint8_t(pair)});
            }
            t.target.push_back(0);labels::state.targets={t};
            std::shared_ptr<const ui::InkGeometry> first;
            for(auto amount:{1,127}) {
                st32(command+12,amount);st32(quantity+16,amount);
                const auto count=submitted;
                inventory(2);
                check(submitted==count+1 && submitted_ink && (!first || first==submitted_ink) &&
                      captured.x>=63 && captured.x+int(captured.width)<=250-36-4 &&
                      captured.y>=16 && captured.y+int(captured.height)<=40 &&
                      ld32(quantity+16)==unsigned(amount) && ld16(quantity+4)==250,
                      "inventory name displaced, crossed or refitted to the live quantity");
                first=submitted_ink;
                const auto &glyphs=first->glyphs;
                check(glyphs.size()==text.size()-std::count(text.begin(),text.end(),U' '),"lost inventory glyph");
                for(unsigned i=0;i<glyphs.size();++i) {
                    const auto &g=glyphs[i];
                    check(g.cell_x==(split?12:16)*16 && g.cell_y==g.cell_x &&
                          g.y==glyphs.front().y+(split && i>=split?12*96*16:0) &&
                          (!split || i!=split || g.x==glyphs.front().x),
                          "inventory shrank, split a word or lost its aligned second line");
                }
            }
        };
        translated(U"Апгрейд",0);
        translated(U"Подкормка для каменных деревьев",9);
        translated(U"Трёхполюсный резонансный культиватор",12);
        labels::state.configured=false;labels::label_font=glyph;
        st64(sp+2216,0x1163f4);
        st32(o+8,(1728+180)*16);st32(o+12,(1824+52)*16);st16(o+22,0);st16(o+24,0);
    }

    for(const auto bad:{
        "AT1-NATIVE-LABELS-0\nfield.4=A\n",
        "AT1-NATIVE-LABELS-1\nfield.4=A\nfield.4=B\n",
        "AT1-NATIVE-LABELS-1\nfield.4=A\nfield.18=B\n",
        "AT1-NATIVE-LABELS-1\nfield.4=A\nactor.8=B\n",
        "AT1-NATIVE-LABELS-1\nsystem.instant=A\nsystem.instant=B\n",
        "AT1-NATIVE-LABELS-1\nfield.4=A\nsystem.unknown=B\n",
        "AT1-NATIVE-LABELS-1\nfield.4=\xff\n",
        "AT1-NATIVE-LABELS-1\nfield.4=\t\n",
        "AT1-NATIVE-LABELS-1\nfield.4= \n",
        "AT1-NATIVE-LABELS-1\nfield.4=XXXXXXXXXXXXXXXXXXXXXX\n",
    }) {
        write(bad);labels::prepare_label_font();run();
        check(drawn==U"試","malformed file leaked any partial edit");
    }
    std::filesystem::remove("native-labels.at1text");
    labels::prepare_label_font();run();
    check(drawn==U"試","missing file did not restore stock native label");
    std::filesystem::create_directory("native-labels.at1text");
    labels::prepare_label_font();run();
    check(drawn==U"試","directory at profile filename did not retain stock label");
    std::filesystem::remove("native-labels.at1text");
    write("AT1-NATIVE-LABELS-1\nfield.4=A\n");
    std::filesystem::rename("native-labels.at1text","source.at1text");
    std::error_code link_error;
    std::filesystem::create_symlink("source.at1text","native-labels.at1text",link_error);
#ifdef _WIN32
    if(link_error.value()==1314) // ERROR_PRIVILEGE_NOT_HELD without Developer Mode
        std::cerr<<"SKIP label symlink rejection: no symlink privilege\n";
    else
#endif
    {
        if(link_error)throw std::system_error(link_error);
        labels::prepare_label_font();run();
        check(drawn==U"試","profile label loader followed symlink");
    }
    {
        // Feed the generated label dispatcher the localized action route it
        // takes before the generic menu-label painter.
        constexpr unsigned table=0x417c30,ink=table+144,
            list=sp+2224+48+16+96,command=0x1790000;
        st32(0x132af0,0x27bdf780);st32(0x13233c,0x27bdf790);
        st32(0x58de80,0x644ef0);st8(0x644ef0,42);
        labels::state.configured=true;labels::state.mode=at1_text::Mode::present;labels::state.font={42};
        labels::Target target;target.source=source;target.original={0x81,0x40,0};
        target.target={0x82,0x60,0};target.ordinary={0x8260};
        st8(source,0x81);st8(source+1,0x40);st8(source+2,0);
        labels::state.targets={target};labels::state.static_sources={{source,0}};
        selector_sprites(table,st16,st32);
        st32(ink+24,source);
        st32(command,0x00030003);st32(command+4,source);
        st64(sp+2216,0x1163f4);st64(sp+2224,list);st64(sp+2232,0);st64(sp+2256,0x11907c);
        st64(sp+2272,0x2bedf4);st64(list-8,0x2bf688);
        st32(list,table);st32(list+4,34);st32(list+8,50);st32(list+12,1);st32(list+16,1);st32(list+24,command);
        st32(o,source);st8(o+4,16);st16(o+22,288);st16(o+24,288);st16(o+174,100);st16(o+176,100);
        st32(o+8,(1728+44)*16);st32(o+12,(1824+52)*16);st8(o+19,96);st8(o+30,8);
        auto action=[&](float scale,unsigned root,bool valid=true,std::u32string_view expected=U"A") {
            ::at1::camera::publish_x_scale(scale);st64(list-8,root);
            Cpu c{};c.r[4].d[0]=ctx;c.r[5].d[0]=o;c.r[21].d[0]=ink;c.r[23].d[0]=ctx;
            c.r[22].d[0]=(1728+34)*16;c.r[30].d[0]=(1824+50)*16;
            c.r[28].d[0]=0xa7ea70;c.r[29].d[0]=sp;c.r[31].d[0]=0x117640;
            const auto before=submitted;drawn.clear();
            const auto initial=c;
            const auto outcome=labels::draw_menu_label(c,menu,{},{},codec);
            if(valid)check(outcome==2 && submitted==before+1 && drawn==expected,
                           "localized action was not painted exactly once");
            else check(!outcome && submitted==before && drawn.empty() &&
                       std::memcmp(&c,&initial,sizeof c)==0,"incoherent choice plate reached label draw");
            check(ld32(o+8)==(1728+44)*16 && ld32(command+4)==source,
                  "dock mutated the source action");
            return captured;
        };
        st32(table+48+16,191); // different width on one of the three plates
        action(1.f,0x2bf688,false);
        st32(table+48+16,190);
        const auto classic=action(1.f,0x2bf688),wide=action(.75f,0x2bf688),other=action(.75f,0x2bf68c);
        check(!classic.wide_origin && !other.wide_origin && wide.wide_origin &&
              (*wide.wide_origin)[0]==wide.x+::at1::ui_coordinates::source::left_dock_delta(.75f) &&
              (*wide.wide_origin)[1]==wide.y,"localized action diverged from plate/pointer dock");
        check(classic.x==wide.x && classic.y==wide.y && classic.rgba==wide.rgba &&
              classic.rgba==other.rgba,"placement changed ink or source origin");
        // A long non-field action still fits the plate's rectangular face,
        // not merely its outer border. Keep every glyph and the 10px anchor.
        st8(o+30,100);
        auto &caption=labels::state.targets.front();
        caption.target.clear();caption.ordinary.clear();
        for(unsigned i=0;i<18;++i) {
            caption.ordinary.push_back(2*i);
            caption.target.insert(caption.target.end(),{0x82,0x60});
        }
        caption.target.push_back(0);
        for(float scale:{1.f,.75f}) {
            const auto ink=action(scale,0x2bf68c,true,U"AAAAAAAAAAAAAAAAAA");
            check(ink.x>=44 && ink.x+int(ink.width)<=34+190-40,"action overlaps selector bevel");
        }
        caption=target;st8(o+30,8);
        // A newly available field command moves this item to the next
        // ordinal. The same template must retain its authored action ID.
        st32(list+12,2);st64(sp+2232,1);
        st32(command+8,0x00030003);st32(command+12,source);
        const auto reordered=action(.75f,0x2bf688);
        check(classic.visual_owner==wide.visual_owner && wide.visual_owner==reordered.visual_owner &&
              classic.visual_owner==ui::VisualOwner{ui::VisualProducer::menu_label,ink,1},
              "field action lost its identity on the real shared widget");
        // Field overrides follow the source ID even when a new row has
        // moved it to ordinal 1. Another selector reusing the same table
        // and source must continue to use its original translation.
        labels::parse_label_edits("AT1-NATIVE-LABELS-1\nfield.4=BB\nfield.5=C\n");
        const auto edited=action(.75f,0x2bf688,true,U"BB");
        check(edited.width>wide.width && edited.visual_owner==reordered.visual_owner &&
              edited.wide_origin==wide.wide_origin && action(1.f,0x2bf688,true,U"BB").rgba==edited.rgba,
              "field edit lost its ink, identity or dock");
        action(.75f,0x2bf68c);
        labels::state.configured=false;
        action(.75f,0x2bf688,true,U"BB");
        action(.75f,0x2bf68c,false);
        st8(source+1,0x41);
        action(.75f,0x2bf688,false);
        st8(source+1,0x40);
        labels::state.configured=true;
        labels::parse_label_edits("AT1-NATIVE-LABELS-1\nfield.4=猫\n");
        check(action(.75f,0x2bf688).rgba==wide.rgba,"missing edit glyph lost the catalog caption");
        labels::parse_label_edits("AT1-NATIVE-LABELS-1\nfield.4=123456789\n");
        action(1.f,0x2bf688); // exceeds this widget's live limit
        labels::parse_label_edits("AT1-NATIVE-LABELS-1\n");
        labels::state.configured=false;
        action(1.f,0x2bf688,false); // untouched native JP fallback
        labels::state.configured=true;
        // The same caption is used on narrow and expanded 23px action
        // plates. Both orders must behave exactly like a cold draw.
        check(labels::label_renderer.bind(+[](char32_t,ui::HighGlyph &tile,int &advance) {
            tile.fill(255);advance=96;return true;
        },76),"bind test action font");
        labels::label_font=labels::bundled_label_glyph;
        const auto cached=action(1.f,0x2bf688,true,U"");
        labels::parse_label_edits("AT1-NATIVE-LABELS-1\nfield.4=BB\n");
        check(action(.75f,0x2bf688,true,U"").width==2*cached.width &&
              action(.75f,0x2bf68c,true,U"").rgba==cached.rgba,
              "cached field edit leaked between selectors");
        labels::parse_label_edits("AT1-NATIVE-LABELS-1\n");
        check(action(.75f,0x2bf688,true,U"").rgba==cached.rgba,
              "cached edited caption survived removal");
        for(int width:{323,170,323,170}) {
            ui::Canvas ink;
            check(labels::prepare_label(U"Текущая цель",ui::LabelRole::inventory_translation,
                      44*16,52*16,{44,50,44+width,73},0,96,ink) &&
                  ink.width==(width==323?216u:168u) && ink.x==44,
                  "cached action failed to refit to the current plate");
        }
        labels::label_font=glyph;
    }
    {
        // Each live craft heading has a different formatter and widget but
        // uses the same stock type-16 centered draw, with the original plate
        // anchoring the text. A proportionally spaced run keeps that anchor.
        constexpr unsigned object=sp+656,owner=0x1900000,cell=288,origin=1728*16;
        const labels::Bytes jp{0x82,0xa0,0x82,0xa0,0},ru{0x82,0x60,0x82,0x60,0x82,0x60,0};
        labels::state.proportional=true;
        labels::state.metrics={{0x8260,{12,12}}};
        labels::state.targets.assign(2,{});
        for(unsigned n=0;n<2;++n){
            auto &t=labels::state.targets[n];
            t.source=0x1760000+n*8;t.original=jp;
            copy_to_ram(t.source,jp.data(),jp.size());
        }
        st64(sp+2216,0x1163f4);st64(sp+2240,owner);st64(sp+2256,0x11907c);
        st32(0x119074,0x0c0458ec);st32(0x1163ec,0x0c045962);
        st32(0x116560,0xae320000);st32(0x117638,0x0c04c8cf);
        st8(object+4,17);st8(object+31,255);st8(object+30,13);
        st16(object+22,cell);st16(object+24,cell);st16(object+174,100);st16(object+176,100);
        constexpr unsigned authored_x[]={311,225,218};
        constexpr unsigned plate_x[]={178,91,76};
        unsigned n=0;
        for(const auto &route:labels::crafting_headings) {
            const auto source=owner+route.source_offset;
            const auto plate=route.widget-48;
            st16(plate+4,plate_x[n]);st16(plate+12,25);
            const auto anchor=origin+authored_x[n++]*16;
            st16(route.widget+4,std::uint16_t((anchor-origin)/16));st16(route.widget+12,16);
            st32(route.widget+24,source);st32(object,source);st32(object+8,anchor);
            st64(sp+2272,route.draw_return);copy_to_ram(source,jp.data(),jp.size());
            st32(route.call,0x0c0f5a46);st32(route.call+4,0x24a50000|(route.format&0xffff));
            st32(route.call+8,0x26100000|((route.widget-96)&0xffff));st32(route.call+12,0xae110078);
            st32(route.draw_return-8,0x0c046418);
            labels::state.crafting_heading={owner,sp+2288,source,route.draw_return,route.call,0,1,jp,ru};
            Cpu c{};c.r[21].d[0]=route.widget;c.r[22].d[0]=origin;c.r[28].d[0]=0xa7ea70;
            c.r[29].d[0]=sp;c.r[31].d[0]=0x117640;
            const auto witness=labels::state.crafting_heading;
            st32(plate+16,0);
            check(!labels::begin_crafting_heading(c,object) && ld32(object)==source &&
                  ld32(object+8)==anchor && labels::state.composed_saved.empty(),
                  "crafting heading without its plate changed the original draw");
            labels::state.crafting_heading=witness;
            st32(plate+16,284);
            check(labels::begin_crafting_heading(c,object),"authenticated crafting heading refused");
            // Retail subtracts half of three fitted cells. Two half-cell
            // advances and the last quad occupy exactly two fitted cells.
            constexpr unsigned face=16*16;
            check(ld16(object+22)==face && ld16(object+24)==face,
                  "crafting heading did not use the square panel face");
            const auto left=ld32(object+8)-3*face/2;
            check(left+face==anchor,"composed heading lost the stock center when glyph advances narrowed");
            c.r[16].d[0]=object;c.r[29].d[0]=sp-2160;
            labels::end(c,0x1324fc);
            check(ld32(object+8)==anchor && ld16(object+22)==cell && ld16(object+24)==cell && ld32(object)==source &&
                  labels::equal(source,jp) && labels::state.composed_saved.empty(),
                  "composed heading did not restore the authored center, cell and source");
        }
    }
    std::cout<<"Native label startup, ownership and UTF-8 paint OK\n";
    return 0;
} catch(const std::exception &e) {std::cerr<<e.what()<<'\n';return 1;}}
