#include "at1_extra_source.hpp"
#include "title_menu_fixture.hpp"
#include <cassert>

namespace src=at1::source_ui;
using Child=src::ExtraChild;
constexpr auto title=TitleMenuMemory::title, extra=title-80-2608, popup=extra+1452;

void extra_menu() {
    TitleMenuMemory m;m.open(1,1);m.select(2);
    src::ExtraSourceContext context{extra,extra+2608,true,false,44,
        {title,title+2464,true,true,0,2,{title,title,44,0x2d3e60,0}},
        {extra,extra,55,0x2d43f4,0}};
    m.u32(extra+2592,0x2d3d0c);m.u32(extra-16,0x2d43f4);m.u32(extra+8,extra);
    m.u32(extra+28,1);m.u32(extra+1032,1);
    constexpr std::array callbacks{0x2d40d4,0x2d4144,0,0x2d4168};
    for(unsigned i=0;i<callbacks.size();++i)m.u32(extra+12+4*i,callbacks[i]);
    m.u32(extra+32,0x2d41c8);m.u32(extra+432,0x2d429c);
    m.u32(popup,0x895e30);m.u32(popup+12,7);m.u32(popup+16,1);m.u32(popup+24,extra+2532);
    m.u16(popup+28+1024,7);m.u16(popup+28+1026,1);m.u16(popup+28+1036,0x700);
    constexpr std::array labels{0xa398d0,0xa398e8,0xa39900,0xa39918,0xa39928,0xa39938,0xa79690};
    for(unsigned i=0;i<labels.size();++i) {
        m.u16(extra+2532+8*i,3);m.u16(extra+2534+8*i,3);m.u32(extra+2536+8*i,labels[i]);
    }
    auto seen=src::observe_extra_source(m.ram,context);
    assert(seen && seen->object==extra && seen->scope==55 && seen->phase==4);
    m.open(0,1);m.select(1);
    seen=src::observe_extra_source(m.ram,context);
    assert(seen && seen->phase==3 && seen->scope==55);
    struct Page {Child child;unsigned row;};
    for(const auto &page:{Page{Child::cards,0},Page{Child::reyvateil,1},Page{Child::grathnode,3},
                          Page{Child::gallery,4},Page{Child::movie,5},Page{Child::music,6}}) {
        context.child_pending=true;
        m.u16(popup+28+1030,page.row);
        assert(src::observe_extra_source(m.ram,context,page.child));
        assert(!src::observe_extra_source(m.ram,context)); // Parent input is suspended.
        m.u16(popup+28+1030,(page.row+1)%7);
        assert(!src::observe_extra_source(m.ram,context,page.child));
    }
    assert(!src::observe_extra_source(m.ram,context,static_cast<Child>(255)));
    context.child_pending=false;context.parent_scope=43;
    assert(!src::observe_extra_source(m.ram,context));
    context.parent_scope=44;
    assert(!src::observe_extra_source(std::span(m.ram).first(extra+2607),context));
}

void music_menu() {
    constexpr unsigned object=0x200000, grid=object+1040, widget=grid+58;
    TitleMenuMemory m;
    src::MusicSourceContext context{object,object+4768,true,true,41,3,
        {object+4768+64,41,7},{object,object,53,0x2d6c4c,0}};
    m.u32(object+4768+8,0x13cd18);m.u32(object+4752,0x2d435c);m.u32(object-16,0x2d6c4c);
    m.u32(object+8,object);m.u32(object+28,1);m.u32(object+1032,1);
    constexpr std::array callbacks{0x2d68e0,0x2d6978,0,0x2d699c};
    for(unsigned i=0;i<callbacks.size();++i)m.u32(object+12+4*i,callbacks[i]);
    m.u32(object+32,0x2d6a04);m.u32(object+432,0x2d6b54);m.u32(object+4740,2);
    constexpr std::array<unsigned,2> ordinals{1,98};
    for(unsigned row=0;row<ordinals.size();++row) {
        const auto ordinal=ordinals[row], label=0x400000+4*row;
        m.ram[0xc3f8a8+ordinal]=1;m.u16(object+4540+2*row,ordinal);m.u16(object+3330+8*row,3);
        m.u32(object+3332+8*row,label);m.u32(0x8963d0+16*ordinal,label);m.u32(0x8963d4+16*ordinal,100+row);
    }
    m.u32(grid,0x434ca0);m.u32(grid+12,10);m.u32(grid+24,2);m.u32(grid+28,1);m.u32(grid+36,object+3328);
    m.u16(widget+1024,2);m.u16(widget+1026,1);m.u16(widget+1036,0x700);
    const auto rows=src::observe_music_rows(m.ram,object);
    assert(rows && rows->count==2 && rows->entries[0].ordinal==1 && rows->entries[1].ordinal==98);
    assert(rows->entries[0].track==100 && rows->entries[1].track==101);
    for(unsigned row:{0u,1u}) {
        m.u16(widget+1030,row);
        const auto seen=src::observe_music_source(m.ram,context,*rows);
        assert(seen && seen->object==object && seen->scope==53 && seen->phase==7);
    }
    m.u16(widget+1030,2);assert(!src::observe_music_source(m.ram,context,*rows));
    m.u16(widget+1030,1);
    m.ram[0xc3f8a8+98]=0;assert(!src::observe_music_source(m.ram,context,*rows));
    m.ram[0xc3f8a8+98]=1;
    m.u32(0x8963d4+16*98,108);assert(!src::observe_music_source(m.ram,context,*rows));
    m.u32(0x8963d4+16*98,101);
    context.mapped=false;
    assert(src::observe_music_source(m.ram,context,{},false));
    assert(!src::observe_music_source(m.ram,context,*rows));
    context.parent_scope=0;context.parent.scope=0;
    assert(!src::observe_music_source(m.ram,context,{},false));
}
int main(){extra_menu();music_menu();}
