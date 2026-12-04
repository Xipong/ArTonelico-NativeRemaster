#include "at1_title_source.hpp"
#include "at1_source_title_session.hpp"
#include "title_menu_fixture.hpp"
#include <cassert>
#include <string_view>

namespace src=at1::source_ui;
constexpr auto title=TitleMenuMemory::title, entry=title-80;
constexpr src::TitleFrameworkWitness caller{title,title,44,0x2d3e60,0};
constexpr src::TitleSourceContext context{title,title+2464,true,false,0,1,caller};

void root_case() {
    TitleMenuMemory memory;
    struct Menu {unsigned load,extra,rows,phase;};
    for(const auto &menu:{Menu{0,0,2,3},Menu{1,0,3,259},Menu{255,1,3,515},Menu{1,1,4,771}}) {
        memory.open(menu.load,menu.extra);
        for(unsigned row=0;row<menu.rows;++row) {
            memory.select(row);
            auto seen=src::observe_title_source(memory.ram,context);
            assert(seen && seen->object==title && seen->scope==44 && seen->phase==menu.phase);
        }
        memory.select(menu.rows);
        assert(!src::observe_title_source(memory.ram,context));
    }
    memory.select(0);
    auto covered=context;covered.child_pending=true;
    assert(!src::observe_title_source(memory.ram,covered));
    memory.u32(title+2416,1800);
    assert(!src::observe_title_source(memory.ram,context));
    assert(!src::observe_title_source(std::span(memory.ram).first(title),context));
}

void extra_case() {
    TitleMenuMemory memory;
    auto parent=context;parent.child_pending=true;
    memory.open(0,1);memory.select(1);
    assert(src::observe_title_extra_scope(memory.ram,parent,entry)==44);
    memory.open(1,1);memory.select(1);
    assert(!src::observe_title_extra_scope(memory.ram,parent,entry)); // Load occupies this row now.
    memory.select(2);
    assert(src::observe_title_extra_scope(memory.ram,parent,entry)==44);
    assert(!src::observe_title_extra_scope(memory.ram,context,entry));
    assert(!src::observe_title_extra_scope(memory.ram,parent,entry+16));
    memory.open(1,0);memory.select(2);
    assert(!src::observe_title_extra_scope(memory.ram,parent,entry));
}

void load_case() {
    TitleMenuMemory memory;memory.open(1,1);
    src::TitleLoadSourceContext context{0,1,caller};
    memory.u32(title+2412,1);
    for(unsigned row=0;row<5;++row) {
        memory.select(row);
        assert(src::observe_title_load_scope(memory.ram,context,entry)==(row==1?44u:0u));
    }
    memory.select(1);context.menu_depth=1;
    assert(!src::observe_title_load_scope(memory.ram,context,entry));
    context.menu_depth=0;memory.u32(entry+16,0);
    assert(!src::observe_title_load_scope(memory.ram,context,entry));
}

void session_case() {
    src::SourceModalSession title, child;
    title.begin(100,200);title.mark_ready(true);title.suspend_child();
    child.begin(120,250);child.mark_ready(true);
    assert(title.ready() && title.child_pending() && child.ready());
    child.end();title.resume_child();
    assert(!child.ready() && !child.object() && child.child_pending());
    assert(title.ready() && title.object()==100 && title.entry()==200 && !title.child_pending());
    title.reset();
    assert(!title.object() && !title.entry() && !title.ready() && !title.child_pending());
}

int main(int argc,char **argv) {
    if(argc!=2)return 2;
    const std::string_view mode=argv[1];
    if(mode=="root")root_case();
    else if(mode=="extra")extra_case();
    else if(mode=="load")load_case();
    else if(mode=="session")session_case();
    else return 2;
}
