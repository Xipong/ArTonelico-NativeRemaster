#include "labels.hpp"
#include "../../at1_crafting_pointer.hpp"
#include "../../at1_story_controls.hpp"
#include "ps2/utf8.hpp"
#include "ps2/memory.hpp"
#include <charconv>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace ps2::at1_ui_text::detail {
std::size_t speaker_edit_index(unsigned id) {
    if(id>=1 && id<=10) return id-1;
    if(id==49) return 10;
    return label_edits.speaker.size();
}

std::u32string &label_edit_row(LabelEdits &edits,std::string_view key) {
    if (key.starts_with("system.")) {
        for (std::size_t i=0;i<std::size(system_label_keys);++i)
            if (system_label_keys[i].key==key) return edits.system[i];
        require(false,"unknown native System label edit key");
    }
    const bool field=key.starts_with("field."), speaker=key.starts_with("speaker.");
    require(field || speaker || key.starts_with("actor."),"unknown native label edit group");
    key.remove_prefix(speaker?8:6);
    unsigned id=0;
    const auto parsed=std::from_chars(key.data(),key.data()+key.size(),id);
    require(parsed.ec==std::errc{} && parsed.ptr==key.data()+key.size() &&
            (key.size()==1 || key.front()!='0'),"invalid native label edit ID");
    if(speaker) {
        const auto at=speaker_edit_index(id);
        require(at<edits.speaker.size(),"unknown native speaker edit ID");
        return edits.speaker[at];
    }
    auto rows=field ? std::span<std::u32string>(edits.field) : std::span<std::u32string>(edits.actor);
    const unsigned base=field?4:0;
    require(id>=base && id-base<rows.size(),"unknown native label edit ID");
    return rows[id-base];
}

std::u32string_view system_label_edit(std::uint32_t source) {
    for (std::size_t i=0;i<std::size(system_label_keys);++i)
        if (system_label_keys[i].source==source) return label_edits.system[i];
    return {};
}

void parse_label_edits(std::string_view input) {
    if(input.starts_with("\xef\xbb\xbf")) input.remove_prefix(3);
    require(::ps2::utf8::valid(input) && input.find('\0')==std::string_view::npos,"invalid native label edit UTF-8");
    const auto line=[&]() {
        const auto end=input.find('\n');
        auto part=input.substr(0,end);
        input.remove_prefix(end==std::string_view::npos?input.size():end+1);
        if(part.ends_with('\r'))part.remove_suffix(1);
        return part;
    };
    require(line()=="AT1-NATIVE-LABELS-1","native label edit header");
    LabelEdits next;
    while(!input.empty()) {
        auto row=line();
        if(row.empty() || row.starts_with('#')) continue;
        const auto eq=row.find('=');
        require(eq!=std::string_view::npos,"native label edit requires key=value");
        auto &value=label_edit_row(next,row.substr(0,eq));
        require(value.empty(),"duplicate native label edit ID");
        require(::ps2::utf8::decode(row.substr(eq+1),21,value)==::ps2::utf8::Error::none &&
                std::any_of(value.begin(),value.end(),[](char32_t ch){return ch!=U' ' && ch!=0x3000;}),
                "invalid UTF-8, empty or overlong native label edit");
        require(std::all_of(value.begin(),value.end(),[](char32_t ch) {
            return (ch>=0x20 && ch<0x7f) || ch==U'…' || ch==U'—' || ch==U'«' || ch==U'»' ||
                   (ch>=0x0400 && ch<=0x045f) || (ch>=0x3000 && ch<=0x30ff) ||
                   (ch>=0x3400 && ch<=0x9fff) || (ch>=0xff01 && ch<=0xffef);
        }),"unsupported native label edit character");
    }
    label_edits=std::move(next);
}

void load_label_edits() {
    label_edits={};
    // PLAYER enters the selected user-data folder before starting the EE.
    const std::filesystem::path file="native-labels.at1text";
    std::error_code ec;
    const auto status=std::filesystem::symlink_status(file,ec);
    if(status.type()==std::filesystem::file_type::not_found && (!ec || ec==std::errc::no_such_file_or_directory))
        return;
    try {
        require(!ec && std::filesystem::is_regular_file(status),"native label edits must be a regular file");
        const auto bytes=read(file,8192);
        require(!bytes.empty(),"empty native label edit file");
        parse_label_edits({reinterpret_cast<const char*>(bytes.data()),bytes.size()});
    } catch(const std::exception &e) {
        std::fprintf(stderr,"[at1-ui] native-labels.at1text rejected: %s\n",e.what());
    }
}
static const ui::Canvas *prepare_cached_label(std::u32string_view text,ui::LabelRole role,int x,int y,
                                coordinates::Rect clip,std::uint32_t color,unsigned opacity,
                                ui::Canvas &scratch,int cell,bool *speaker_width_exceeded,bool speaker_extended,bool fit_speaker,
                                const ::at1::text_renderer::LabelColumn *column) {
    if(color>0xffffffu || !opacity || opacity>128)return nullptr;
    const bool reusable=label_font==bundled_label_glyph && label_renderer.ready();
    const int origin_x=int(coordinates::floor_div(x,16)),origin_y=int(coordinates::floor_div(y,16));
    const auto phase_x=x-origin_x*16,phase_y=y-origin_y*16;
    // Narrow action plates and inventory rows can shrink or vertically
    // clamp the ink. When even full cells fit around the baseline, integer
    // translation alone must reuse the same immutable coverage.
    // A proportional column and a fixed-cell label never share geometry.
    const int cell_key=column ? -column->cell*16 : cell;
    bool fit_row=column || role==ui::LabelRole::centered_choice;
    if(!column && role==ui::LabelRole::inventory_translation && !cell && text.size()<=ui::label_glyph_limit(role)) {
        const auto style=ui::label_style(role);
        const auto baseline=origin_y+style.baseline;
        fit_row=clip.left>origin_x || clip.right<origin_x+int(text.size())*style.cell+(phase_x!=0) ||
                clip.top>baseline-style.cell || clip.bottom<baseline+style.cell+(phase_y!=0);
    }
    const auto clip_key=(speaker_extended || fit_speaker || fit_row)
        ? std::array{clip.left-origin_x,clip.top-origin_y,clip.right-origin_x,clip.bottom-origin_y}
        : std::array<int,4>{};
    const auto visible=[&]{
        if(!scratch.ink || !scratch.ink->max_label_alpha4 ||
           scratch.x<clip.left || scratch.y<clip.top ||
           scratch.x+int(scratch.width)>clip.right || scratch.y+int(scratch.height)>clip.bottom)return false;
        const auto a=scratch.ink->max_label_alpha4;
        return (scratch.ink->mode==ui::OutlineMode::speaker?
            (((a*128+7)/15)*opacity+64)/128:(a*opacity+7)/15)!=0;
    };
    if(reusable) {
        const auto found=std::find_if(prepared_labels.begin(),prepared_labels.end(),[&](const auto &entry){
            return entry.matches(text,role,phase_x,phase_y,cell_key,clip_key,fit_speaker);
        });
        if(found!=prepared_labels.end()) {
            scratch=found->local;scratch.x+=origin_x;scratch.y+=origin_y;
            scratch.ink_rgb=color;scratch.ink_opacity=opacity;
            prepared_labels.splice(prepared_labels.begin(),prepared_labels,found);
            return visible()?&scratch:nullptr;
        }
    }
    if(!::at1::text_renderer::make_label_ink(text,role,x,y,clip,color,label_font,scratch,cell,reusable,speaker_width_exceeded,fit_speaker,column) ||
       !visible())return nullptr;
    scratch.ink_opacity=opacity;
    if(reusable) {
        auto local=scratch;local.x-=origin_x;local.y-=origin_y;local.ink_rgb=0;local.ink_opacity=128;
        prepared_labels.emplace_front(PreparedLabel{std::u32string(text),role,phase_x,phase_y,cell_key,clip_key,fit_speaker,
            std::move(local),label_renderer.generation()});
        while(prepared_labels.size()>32)prepared_labels.pop_back();
    }
    return &scratch;
}

const ui::Canvas *prepare_label(std::u32string_view text,ui::LabelRole role,int x,int y,
                                coordinates::Rect clip,std::uint32_t color,unsigned opacity,
                                ui::Canvas &scratch,int cell,bool *speaker_width_exceeded,bool speaker_extended,bool fit_speaker) {
    return prepare_cached_label(text,role,x,y,clip,color,opacity,scratch,cell,speaker_width_exceeded,
                                speaker_extended,fit_speaker,nullptr);
}

std::span<const std::uint8_t> menu_source_bytes(const MenuLabel &label,std::array<std::uint8_t,17> &original) {
    std::size_t size=0;
    for (auto p:label.pairs) if (p) { original[size++]=p>>8;original[size++]=p&255; }
    original[size]=0;
    return std::span(original).first(size+1);
}

std::optional<LabelText> menu_text(const MenuLabel &label,std::span<const MenuCodepoint> pairs,
                                   unsigned limit,std::u32string_view edit) {
    std::array<std::uint8_t,17> original{};
    const auto source_bytes=menu_source_bytes(label,original);
    if (!equal(label.source,source_bytes)) return {};
    LabelText result;
    if(edit.size()<=limit && edit.size()<=result.edited.size()) {
        std::copy(edit.begin(),edit.end(),result.edited.begin());result.edit_size=std::uint8_t(edit.size());
    }
    const auto i=find_source(label.source);
    const auto text=state.configured && state.mode==at1_text::Mode::present && i<state.targets.size()
        ? std::span<const std::uint8_t>(state.targets[i].target) : std::span<const std::uint8_t>(source_bytes);
    if (text.size()>=3 && text.size()<=43 && (text.size()&1) && !text.back() && text.size()/2<=limit) {
        for (std::size_t at=0;at+1<text.size();at+=2) {
            const auto pair=std::uint16_t(text[at]*256+text[at+1]);
            auto ch=at1_text::translated_glyph_scalar(pair);
            if (!ch) {
                const auto row=std::lower_bound(pairs.begin(),pairs.end(),pair,
                    [](const auto &v,std::uint16_t p){ return v.pair<p; });
                if (row==pairs.end() || row->pair!=pair) { result.value_size=0;break; }
                ch=row->scalar;
            }
            result.decoded[result.value_size++]=ch;
        }
    }
    return result;
}

const ui::Canvas *prepare_menu_text(const LabelText &text,ui::LabelRole role,int x16,int y16,
                                    coordinates::Rect clip,std::uint32_t color,unsigned opacity,
                                    ui::Canvas &canvas) {
    if(text.edit_size)
        if(const auto *prepared=prepare_label(text.edit(),role,x16,y16,clip,color,opacity,canvas))return prepared;
    return text.value_size?prepare_label(text.value(),role,x16,y16,clip,color,opacity,canvas):nullptr;
}

bool menu_canvas(const MenuLabel &label,std::span<const MenuCodepoint> pairs,std::uint32_t o,std::uint32_t owner,
                 ui::LabelRole role,coordinates::Rect clip,std::u32string_view edit={},int wide_dx=0,
                 unsigned visual_part=0) try {
    const auto submit=ui::submitter.load();
    if (!submit || ld16(o+20) || ld16(o+26) || ld16(o+28) || ld8(o+31)!=255 ||
        ld8(o+4)!=(ui::label_style(role).centered?17:16)) return false;
    const auto text=menu_text(label,pairs,ld8(o+30),edit);
    if(!text)return false;
    const auto x=ld32(o+8),y=ld32(o+12);
    constexpr auto ox=coordinates::gs_origin_x*16,oy=coordinates::gs_origin_y*16;
    if (x<ox || x>=ox+coordinates::width*16 || y<oy || y>=oy+coordinates::height*16) return false;
    const auto opacity=ld8(o+19);
    if (!opacity) return true; // Intentional hide, not a failed visible draw.
    const auto color=retail_rgb(ld8(o+16))|(retail_rgb(ld8(o+17))<<8)|(retail_rgb(ld8(o+18))<<16);
    ui::Canvas canvas;
    const auto *prepared=prepare_menu_text(*text,role,int(x-ox),int(y-oy),clip,color,opacity,canvas);
    canvas.visual_owner={ui::VisualProducer::menu_label,owner,visual_part};
    if(prepared && wide_dx)canvas.wide_origin={{canvas.x+wide_dx,canvas.y}};
    return prepared && submit(*prepared);
} catch(const std::bad_alloc &) {
    // The owner turns this refusal into a fatal draw error; it never replays
    // the label through another renderer.
    return false;
}

} // namespace ps2::at1_ui_text::detail

namespace ps2::at1_ui_text {
using namespace detail;

std::optional<LabelText> system_value(std::uint32_t source) {
    const auto labels=system_labels.labels;
    const auto label=std::find_if(labels.begin(),labels.end(),[=](const auto &v){return v.source==source;});
    return label==labels.end()?std::nullopt:menu_text(*label,system_labels.pairs,100,system_label_edit(source));
}

const ui::Canvas *prepare_setting_value(const LabelText &text,int x16,int y16,unsigned opacity,ui::Canvas &scratch) {
    if(!label_font_ready())return nullptr;
    return prepare_menu_text(text,ui::LabelRole::setting_value,x16,y16,
        {0,0,coordinates::width,coordinates::height},0xffffffu,opacity,scratch);
}

const ui::Canvas *prepare_speaker_name(unsigned id,std::u32string_view translated,int x16,int y16,
                                       std::uint32_t rgb,unsigned opacity,ui::Canvas &scratch,bool *width_exceeded,
                                       int extend_left,int extend_right,::at1::ui_coordinates::Edge dock,SpeakerFit fit) {
    constexpr int width=ui::speaker_box_width;
    if(width_exceeded)*width_exceeded=false;
    if(!label_font_ready() || x16<0 || x16>(coordinates::width-width)*16 ||
       y16<0 || y16>(coordinates::height-31)*16 || !opacity || opacity>128 ||
       extend_left<0 || extend_right<0 || extend_left>coordinates::width || extend_right>coordinates::width) return nullptr;
    const auto left=int(coordinates::floor_div(x16,16));
    const auto top=int(coordinates::floor_div(y16,16));
    const coordinates::Rect clip{std::max(0,left-extend_left),top+7,
                                 std::min(int(coordinates::width),left+width+extend_right),top+31};
    const auto paint=[&](std::u32string_view value,bool *out=nullptr) {
        const auto *canvas=prepare_label(value,ui::LabelRole::speaker_name,x16+width*8,y16+6*16,clip,rgb,opacity,
            scratch,0,out,extend_left||extend_right,fit==SpeakerFit::fit_width);
        using ::at1::ui_coordinates::Edge;
        if (canvas && dock!=Edge::center) {
            // Leard and Lyner's original outlined names start/end 38 source
            // pixels from the speech-frame edge. The retail slot starts 21
            // pixels in. Keep that bearing when Russian ink is narrower.
            constexpr int inset=17;
            const int ink_width=int(scratch.width);
            const int aligned=dock==Edge::start ? left+inset : left+width-inset-ink_width;
            scratch.x=std::clamp(aligned,clip.left,clip.right-ink_width);
        }
        return canvas;
    };
    const auto at=speaker_edit_index(id);
    if(at<label_edits.speaker.size() && !label_edits.speaker[at].empty())
        if(const auto *prepared=paint(label_edits.speaker[at])) return prepared;
    return paint(translated,width_exceeded);
}
constexpr unsigned menu_draw_caller=0x117640;

// Measure the actual retained outlines (96 units), not the separate guest
// 24px glyph table. No line command is written back into the item name.
static std::size_t inventory_break(const Target &target,std::u32string_view text,
    std::span<const ui::LabelLayout::Placed> glyphs,int cell,int width) {
    std::array<flow::Token,ui::label_glyph_limit(ui::LabelRole::inventory_translation)> storage;
    auto tokens=std::span(storage).first(text.size());
    for(unsigned i=0;i<text.size();++i) {
        const auto &g=glyphs[i].glyph;
        const auto pair=std::uint16_t(target.target[2*i]*256u+target.target[2*i+1]);
        const bool join=text[i]==U'\u00a0';
        auto &token=tokens[i];
        token=flow::glyph(2*i,pair,join?U' ':text[i],std::max(ui::label_font_units,g.advance*cell),
                          g.ink.x0<g.ink.x1?g.ink.x1*cell:0);
        token.join_space=join;
    }
    flow::mark_russian_links(tokens,[&](unsigned at){return text[at/2];});
    flow::Layout plan;
    if(flow::plan(target.target,tokens,width,plan,flow::Wrap::readable,2)!=flow::Error::none &&
       (target.join_offsets.empty() || flow::plan(target.target,tokens,width,plan,flow::Wrap::readable_flexible,2)!=flow::Error::none))
        return text.size();
    for(unsigned i=0;i<plan.offsets.size();++i)if(plan.offsets[i]!=2*i)return i;
    return text.size();
}

// Plain field Items row names. The same type-15 leaf is used by other lists;
// only accept the ranged draw from this item menu and its live row command.
int draw_inventory_name(Cpu &c,std::span<const MenuCodepoint> pairs,
                        unsigned sp,unsigned w,unsigned ctx) {
    constexpr unsigned caller=menu_draw_caller, object_offset=464;
    const auto object=sp+object_offset;
    if(!span(sp,2408) || ld16(w+12)!=15 || ld32(w)!=0xc265b0 ||
       ld32(w+16) || ld32(w+20) || (c.r[4].d[0]!=ctx || c.r[5].d[0]!=object) ||
       (ld64(sp+2280)!=0x142658 && ld64(sp+2280)!=0x1426b8) ||
       ld64(sp+2352)!=0x14278c || ld64(sp+2384)!=0x31ae04 || ld64(sp+2400)!=0x2c497c)
        return 0;
    // 31BF00 passes the mode-3 layout to 142CA8/142D70. The command
    // arena ends at the next parent member, the row-to-item map at +20416.
    constexpr unsigned base=0x4207b0, visible=10, first_slot=6, slots_per_row=4, widget_size=48;
    constexpr unsigned list_offset=16, commands_offset=2304-list_offset, commands_per_row=5;
    constexpr unsigned row_bytes=commands_per_row*8, row_capacity=(20416-2304)/row_bytes;
    const auto list=ld64(sp+2232),owner=ld64(sp+2368);
    if(owner>=kRamSize || list>=kRamSize || !span(std::uint32_t(list),commands_offset) || list!=owner+2704)
        return 0;
    if(ld16(list-12)!=3) return 0; // mode 4 has another numeric field
    const auto source=ld32(w+24);
    const auto refuse=[&](const char *why) {
        static bool reported=false;
        if(!reported) {
            reported=true;
            std::fprintf(stderr,"[at1-ui] native Items name refused: source=%08x reason=%s\n",source,why);
        }
        return 0;
    };
    if(ld8(0xa76fb2) || ld8(0xa76fb3)) return refuse("retail-font-reload");
    constexpr unsigned first=base+first_slot*widget_size, widget_row_bytes=slots_per_row*widget_size;
    if(ld32(list)!=base || ld32(list+12)!=visible || ld32(list+16)!=first_slot ||
       ld32(list+20)!=slots_per_row || ld32(list+28)!=commands_per_row || w<first ||
       (w-first)%widget_row_bytes || (w-first)/widget_row_bytes>=visible)
        return refuse("widget-layout");
    const auto row=(w-first)/widget_row_bytes, count=ld32(list+24), start=ld32(list+2144);
    const auto command_base=ld32(list+36);
    if(count>row_capacity || start>=count || row>=count-start || command_base!=list+commands_offset ||
       !span(command_base,count*row_bytes))
        return refuse("command-arena");
    const auto command=command_base+(start+row)*row_bytes;
    const auto max_glyphs=std::min(21u,unsigned(ld8(object+30)));
    if(ld16(command) || ld16(command+2)!=3 || ld32(command+4)!=source ||
       ld32(object)!=source || !span(source,max_glyphs*2+1)) return refuse("name-command");
    // Original 0x1321b4..0x1321fc advances by (+22 * runScale/100 +
    // tracking +26) * (+174)/100. Plain mode-3 names have a 100% run,
    // zero tracking and unscaled square cells, as built by 0x117164.
    const auto cell16=ld16(object+22);
    if((ctx&15u) || !span(ctx,104) ||
       static_cast<std::int32_t>(ld32(ctx+100))<0 || ld8(object+4)!=16 || ld16(object+20) || cell16!=18*16 || ld16(object+24)!=cell16 ||
       ld16(object+26) || ld16(object+28) || ld16(object+174)!=100 || ld16(object+176)!=100 ||
       ld8(object+31)!=255 || !ld8(object+19))
        return refuse("draw-context");
    const Target *localized=nullptr;
    if(state.configured && state.mode==at1_text::Mode::present && binding()) {
        const auto at=find_source(source);
        if(at<state.targets.size()) {
            const auto &t=state.targets[at];
            if(!t.format && !t.external && t.controls.empty())localized=&t;
        }
    }
    constexpr auto stock_role=ui::LabelRole::menu_item;
    constexpr auto ru_role=ui::LabelRole::inventory_translation;
    std::array<char32_t,ui::label_glyph_limit(ru_role)> text{};
    unsigned n=0;
    const auto byte=[&](unsigned i){return localized?localized->target[i]:ld8(source+i);};
    const auto limit=localized?unsigned(localized->ordinary.size()):max_glyphs;
    if(limit>text.size() || (localized && localized->target.size()!=limit*2+1))return refuse("name-length");
    for(;n<limit && byte(n*2);++n) {
        const auto pair=std::uint16_t(byte(n*2)*256u+byte(n*2+1));
        if(localized)if(const auto ch=at1_text::translated_glyph_scalar(pair)){text[n]=ch;continue;}
        const auto found=std::lower_bound(pairs.begin(),pairs.end(),pair,
            [](const auto &entry,std::uint16_t code){return entry.pair<code;});
        if(pair<0x8000 || !byte(n*2+1) || found==pairs.end() || found->pair!=pair)
            return refuse("non-literal-name"); // controls or a non-retail glyph code
        text[n]=found->scalar;
    }
    if(!n || byte(n*2)) return refuse("name-length");
    const auto x=ld32(object+8),y=ld32(object+12);
    constexpr unsigned ox=coordinates::gs_origin_x*16,oy=coordinates::gs_origin_y*16;
    if(x<ox || x>=ox+coordinates::width*16 || y<oy || y>=oy+coordinates::height*16)
        return refuse("name-position");
    const auto submit=ui::submitter.load();
    require(submit && label_font_ready(),"owned native Items renderer is unavailable");
    // The right-aligned quantity retains all of its original digit cells.
    const int left=int(x-ox)/16, top=int(y-oy)/16;
    const auto quantity=w+widget_size, amount=ld32(command+12);
    // 31B044/31B4E0 publish a signed-byte amount and packed stock tint.
    // 117648 decodes that tint; it is not a second decimal quantity.
    constexpr unsigned quantity_tint=0x433dde80;
    if(ld32(quantity)!=0x40ce90 || ld16(quantity+12)!=20 ||
       ld32(command+8)!=0x00010001 || amount>127 || ld32(quantity+16)!=amount ||
       ld32(command+32)!=0x00020001 || ld32(command+36)!=quantity_tint || ld32(quantity+20)!=quantity_tint)
        return refuse("quantity-command");
    // 119a94 font 2 measures U1-U0+1 for the live nonnegative decimal;
    // each of the ten bound 40ce90 digit descriptors is exactly 12 px.
    unsigned digits=1;
    for(auto value=amount;value>=10;value/=10) ++digits;
    const int reserve=localized ? 3*12+4 : int(12*digits);
    const int right=left+int(std::int16_t(ld16(quantity+4)))-int(std::int16_t(ld16(w+4)))-reserve;
    // Centre the 24px pitch about the retail 18px run. The same 147px
    // column is available for every amount, from zero through 127.
    const int row_top=localized ? std::max(0,top-3) : top;
    const coordinates::Rect clip{left,row_top,right,row_top+24};
    ui::Canvas canvas;
    const auto color=retail_rgb(ld8(object+16))|(retail_rgb(ld8(object+17))<<8)|(retail_rgb(ld8(object+18))<<16);
    // Restore authored joins to the cache key; the face paints an ordinary blank.
    if(localized)for(auto at:localized->join_offsets)if(at/2<n)text[at/2]=U'\u00a0';
    const std::u32string_view name{text.data(),n};
    const ::at1::text_renderer::LabelColumn column{16,12,[&](auto glyphs,int cell,int width){
        return inventory_break(*localized,name,glyphs,cell,width);
    }};
    const auto *prepared=prepare_cached_label(name,localized?ru_role:stock_role,int(x-ox),int(y-oy),
        clip,color,ld8(object+19),canvas,localized?0:cell16,nullptr,false,false,localized?&column:nullptr);
    require(prepared,"owned native Items layout refused");
    canvas.visual_owner={ui::VisualProducer::inventory_label,w,0};
    require(submit(*prepared),"owned native Items submission refused");
    static bool reported=false;
    if(!reported) {
        reported=true;
        std::fprintf(stderr,"[at1-ui] native Items name drawn: source=%08x row=%u commands=%u\n",
                     source,row,commands_per_row);
    }
    c.r[31].d[0]=caller;c.pc=caller;return 2;
}

// 2bec78 reuses one widget table for every row of a selector. Authenticate
// the active command, plate and generated text object before replacing ink.
// Type 15: a single left-aligned action. Type 16: two centred passes sharing
// the same string (shadow/face). Never derive an anchor from a translated word.
constexpr unsigned choices=0x417c30,choice_caption=choices+3*48;
constexpr unsigned travel=0x895570,travel_shadow=travel+2*48,travel_face=travel+3*48;

bool travel_command(unsigned list,unsigned row,unsigned source) {
    const auto commands=ld32(list+24);
    if(ld32(list)!=travel || ld32(list+16)!=3 || commands!=list+1080 ||
       ld32(list+12)>25 || !span(commands,24*(row+1)))return false;
    const auto command=commands+row*24;
    if(ld32(command)!=0x00030002 || ld32(command+4)!=source ||
       ld32(command+8)!=0x00030003 || ld32(command+12)!=source ||
       ld32(command+16) || ld32(command+20)!=unsigned(row+1==ld32(list+12)))return false;
    for(unsigned i=0;i<2;++i) {
        const auto plate=travel+48*i,sprite=ld32(plate),w=travel_shadow+48*i;
        if(sprite!=0x414500+40*i || ld32(plate+4) || ld16(plate+12) ||
           ld16(sprite+10)!=200 || ld16(sprite+12)!=30 ||
           ld32(w)!=0xc265b0 || ld16(w+12)!=16 || ld32(w+16) || ld32(w+20)!=20 ||
           ld32(w+24)!=source || ld32(w+4)!=(i?0x0004005fu:0x00060061u) ||
           ld32(w+28)!=(i?0x80808080u:0x80000000u))return false;
    }
    return true;
}

unsigned action_width(unsigned list,unsigned row,unsigned source) {
    const auto commands=ld32(list+24);
    if(ld32(list)!=choices || ld32(list+16)!=1 || !span(commands,8*(row+1)))return 0;
    const auto command=commands+8*row;
    if(ld32(command)!=0x00030003 || ld32(command+4)!=source ||
       ld32(choice_caption)!=0x411100 || ld16(choice_caption+12)!=15 ||
       ld32(choice_caption+4)!=0x0002000a || ld32(choice_caption+16) || ld32(choice_caption+20))return 0;
    // The three stock plates are resized together by the retail selector
    // constructor (e.g. shop and synthesis). Admit the actual coherent
    // aperture, never impose the shop's 190px width on all action menus.
    const auto width=ld32(choices+16);
    if(width<=20 || width>coordinates::width)return 0;
    constexpr std::array<unsigned,3> sprites{0x412270,0x4122c0,0x412220};
    for(unsigned i=0;i<sprites.size();++i) {
        const auto plate=choices+48*i;
        if(ld32(plate)!=sprites[i] || ld32(plate+4) || ld16(plate+12)!=25 ||
           ld32(plate+16)!=width || ld32(plate+20)!=(i==2?23u:25u))return 0;
    }
    return width;
}

int draw_choice_label(Cpu &c,unsigned sp,unsigned w,unsigned ctx,std::span<const MenuLabel> main) {
    const bool centered=w==travel_shadow || w==travel_face;
    const unsigned o=sp+(centered?656:464),cell=centered?20:18;
    if((state.configured && state.mode!=at1_text::Mode::present) ||
       c.r[5].d[0]!=o || c.r[4].d[0]!=ctx)return 0;
    const auto list=ld64(sp+2224),row=ld64(sp+2232);
    if(list>=kRamSize || !span(unsigned(list),1080) || ld32(list+20) ||
       row>=ld32(list+12) || row>=1024)return 0;
    const auto source=ld32(w+24);
    const auto width=centered?(travel_command(unsigned(list),unsigned(row),source)?200u:0u):
                              action_width(unsigned(list),unsigned(row),source);
    if(!width)return 0;
    if(ld32(o)!=source || ld8(o+4)!=(centered?17:16) || ld16(o+20) ||
       ld16(o+22)!=cell*16 || ld16(o+24)!=cell*16 || ld16(o+26) || ld16(o+28) ||
       ld8(o+31)!=255 || ld16(o+174)!=100 || ld16(o+176)!=100 ||
       ld8(0xa76fb2) || ld8(0xa76fb3))return 0;
    // The field selector shares its widget with shops and synthesis.
    // Only its own authenticated action ID may read a field.* override.
    const bool field=!centered && at1_crafting_pointer::field_menu_row(guest_source_ram(),sp,w);
    auto part=row;
    std::u32string_view edit;
    if(field) {
        const auto label=std::find_if(main.begin(),main.end(),[&](const auto &v){return v.source==source;});
        if(label!=main.end()) {
            const auto id=std::size_t(label-main.begin());
            part=id+1;
            if(id<label_edits.field.size()) {
                const auto &value=label_edits.field[id];
                std::array<std::uint8_t,17> original;
                if(!value.empty() && value.size()<=ld8(o+30) && equal(source,menu_source_bytes(*label,original)))
                    edit=value;
            }
        }
    }
    if(!state.configured && edit.empty())return 0;
    std::array<char32_t,ui::label_glyph_limit(ui::LabelRole::inventory_translation)> text{};
    std::size_t n=0;
    if(state.configured) {
        const auto index=find_source(source);
        if(index>=state.targets.size() || !binding())return 0;
        const auto &t=state.targets[index];
        n=t.ordinary.size();
        if(t.external || t.format || !t.controls.empty() || !n || n>=ld8(o+30) ||
           n>text.size() || t.target.size()!=2*n+1)return 0;
        for(unsigned i=0;i<n;++i) {
            const auto pair=std::uint16_t(t.target[2*i]*256+t.target[2*i+1]);
            // The Russian compiler lowers both guillemets to retail double quotes.
            text[i]=pair==0x8167 ? U'«' : pair==0x8168 ? U'»' : at1_text::translated_glyph_scalar(pair);
            if(!text[i])return 0;
        }
    }
    const auto x=c.r[22].w[0],y=c.r[30].w[0];
    constexpr unsigned ox=coordinates::gs_origin_x*16,oy=coordinates::gs_origin_y*16;
    const unsigned height=centered?30:23;
    if(x<ox || x>ox+(coordinates::width-width)*16 || y<oy || y>oy+(coordinates::height-height)*16 ||
       ((x|y)&15u) || ld32(o+8)!=x+ld16(w+4)*16u || ld32(o+12)!=y+ld16(w+6)*16u)return 0;
    const int left=int(x-ox)/16,top=int(y-oy)/16;
    const auto opacity=ld8(o+19);
    if(opacity) {
        const auto submit=ui::submitter.load();
        if(!submit || !label_font_ready() || opacity>128)return 0;
        const auto color=retail_rgb(ld8(o+16))|(retail_rgb(ld8(o+17))<<8)|(retail_rgb(ld8(o+18))<<16);
        ui::Canvas canvas;
        const auto prepare=[&](std::u32string_view value) {
            if(centered) {
                // Type 16 positions each run at its horizontal centre and
                // cell top. Centre visible ink on the original cell band
                // for both passes, retaining the same space to fit long rows.
                const int cx=left+ld16(w+4),cy=top+ld16(w+6)+int(cell/2);
                const int half_width=int(width/2)-10,half_height=int(height/2)-3;
                const coordinates::Rect clip{cx-half_width,cy-half_height,cx+half_width,cy+half_height};
                return prepare_label(value,ui::LabelRole::centered_choice,
                    cx*16,cy*16,clip,color,opacity,canvas);
            }
            // Type 25 stretches the middle only. Its 64px right cap has
            // a diagonal across the last 40px of the lettering band, on
            // both the normal and highlighted plates, regardless of width.
            constexpr int bevel=40;
            const coordinates::Rect clip{left+10,top,left+int(width)-bevel,top+int(height)};
            return prepare_label(value,ui::LabelRole::inventory_translation,
                clip.left*16,(top+2)*16,clip,color,opacity,canvas);
        };
        if((edit.empty() || !prepare(edit)) && (!n || !prepare({text.data(),n})))return 0;
        if(field) {
            const auto dx=::at1::ui_coordinates::source::left_dock_delta();
            if(dx)canvas.wide_origin={{canvas.x+dx,canvas.y}};
        }
        canvas.visual_owner={ui::VisualProducer::menu_label,w,part};
        require(submit(canvas),"owned native choice submission refused");
    }
    c.pc=menu_draw_caller;
    return 2;
}

namespace {
constexpr unsigned shop_glyph_table=0x40ce90;
constexpr int shop_label_gap=4, shop_digit_width=12;
constexpr unsigned shop_list_table=0x429510,shop_wallet_table=0x417d20,shop_total_table=0x428490;

struct ShopNumberLabel {
    unsigned number=0,source=0,index=0;
    int panel_width=0;
    bool suffix=false,price=false;
};
ShopNumberLabel shop_number_label(unsigned sp,unsigned w) {
    // Identify each type-20 amount from the original owner and row layout.
    if(w>=shop_list_table+6*48 && w<shop_list_table+71*48 &&
       (w-shop_list_table)%48==0 && span(sp,2416)) {
        const auto i=(w-shop_list_table)/48-6, field=i%13;
        if(field!=5 && field!=7 && field!=10)return {};
        if(ld64(sp+2216)!=0x116480 ||
           (ld64(sp+2280)!=0x142658 && ld64(sp+2280)!=0x1426b8) ||
           ld64(sp+2352)!=0x14278c || ld64(sp+2384)!=0x2e62e4)return {};
        const auto list=ld64(sp+2232);
        if(list>=kRamSize || list<0x100000+2224 || (list&15))return {};
        // The shop framework has two entry points; both pass the same
        // layout to 2E62D4, with different arena offsets.
        const auto g=unsigned(list),caller=unsigned(ld64(sp+2400));
        const bool standard=caller==0x2dbc14 || caller==0x2dbc58;
        const auto offset=standard?2224u:7584u;
        if(g<0x100000+offset)return {};
        const auto o=g-offset,phase=unsigned(ld16(o));
        if(!span(o,standard?73584:0x13560) || ld32(o+8)!=o ||
           ld32(o+24)!=(standard?0x2dbba8u:0x2e1420u) ||
           ld32(g)!=shop_list_table || ld32(g+12)!=5 || ld32(g+16)!=6 ||
           ld32(g+20)!=13 || ld32(g+28)!=13 || ld32(g+32)!=5 ||
           ld32(shop_list_table)!=0x411020 || ld32(shop_list_table+16)!=289) return {};
        if(standard) {
            if(ld16(o+2)!=phase || phase!=(caller==0x2dbc14?3u:10u))return {};
        } else {
            // Approved list producer returns in the alternate dispatcher.
            constexpr unsigned returns[]={0,0,0,0,0x2e148c,0,0x2e14e4,0x2e1518,0x2e1534,
                0x2e15bc,0x2e1628,0x2e1658,0x2e1694,0,0x2e158c,0,
                0x2e15bc,0x2e1628,0x2e1658,0x2e1694,0,0};
            if(phase>=std::size(returns) || !returns[phase] || caller!=returns[phase])return {};
        }
        // Both stores call 2E6BE0 with mode 1 for sales. 2E66FC replaces
        // the stock caption, hides field 8 and puts the price in field 9.
        if(field==7 && ld16(g+0x10bb0)==1) {
            if(ld32(w+48)!=shop_glyph_table || ld16(w+48+12)!=20 || ld16(w+48+8)!=0xffff)return {};
            return {w+2*48,0xa3f188,i/13,289,false,true};
        }
        // The standard table has initial literals of its own. Both stores
        // also receive the row pointers written by 2E6450 and 2E66FC.
        const unsigned initial=field==5?0x94d600u:field==7?0x94d608u:0x94d2a8u;
        const unsigned live=field==5?0xa797b0u:field==7?0xa797b8u:0xa797c0u;
        const unsigned source=standard && ld32(w+24)==initial ? initial : live;
        return {field==10?w-48:w+48,source,i/13,289,field==10};
    }
    if(!span(sp,2320) || ld64(sp+2216)!=0x1163f4 || ld64(sp+2256)!=0x11907c)return {};
    const auto caller=ld64(sp+2272);
    if(w==shop_wallet_table+4*48 && caller==0x2bfe50 &&
       ld32(shop_wallet_table)==0x411020 && ld32(shop_wallet_table+16)==192)
        return {w-48,0x94d2a8,0,192,true};
    if(w==shop_total_table+8*48 && caller==0x309578 &&
       ld32(shop_total_table)==0x411020 && ld32(shop_total_table+16)==286) {
        const auto q=ld64(sp+2232),outer=ld64(sp+2312);
        const bool standard=outer==0x2dbce0;
        const auto offset=standard?73360u:0x13480u;
        if(q>=kRamSize || q<0x100000+offset)return {};
        const auto o=unsigned(q)-offset,phase=unsigned(ld16(o));
        if(!span(o,standard?73584:0x13560) || ld32(o+8)!=o ||
           ld32(o+24)!=(standard?0x2dbba8u:0x2e1420u))return {};
        if(standard) {
            if((phase!=6 && phase!=13) || ld16(o+2)!=phase)return {};
        } else if((outer==0x2e163c && (phase==10 || phase==17)) ||
                  (outer==0x2e166c && (phase==11 || phase==18)) ||
                  (outer==0x2e16a8 && (phase==12 || phase==19))) {
            // Alternate shop shares the quantity panel with its own currency.
        } else return {};
        return {w-48,standard?0x94d2a8u:0xa79a18u,0,286,true};
    }
    return {};
}

int draw_shop_number_label(Cpu &c,unsigned sp,unsigned w,unsigned ctx) {
    if(!state.configured || state.mode!=at1_text::Mode::present ||
       ld32(w)!=0xc265b0 || ld16(w+12)!=15 || ld16(w+8) ||
       (ctx&15u) || !span(ctx,104) || static_cast<std::int32_t>(ld32(ctx+100))<0 ||
       ld8(0xa76fb2) || ld8(0xa76fb3) ||
       ld32(0x56e288)!=0x3f800000 || ld32(0x56e28c)!=0x3f800000)return 0;
    const auto pair=shop_number_label(sp,w);
    if(!pair.number || ld32(w+24)!=pair.source ||
       ld32(pair.number)!=shop_glyph_table || ld16(pair.number+12)!=20 || ld16(pair.number+8) || !binding()) return 0;
    const auto object=sp+464;
    if(c.r[5].d[0]!=object || c.r[4].d[0]!=ctx || ld32(object)!=pair.source || ld8(object+4)!=16 ||
       ld16(object+20) || ld16(object+22)!=ld16(object+24) ||
       ld16(object+26) || ld16(object+28) || ld16(object+174)!=100 || ld16(object+176)!=100 ||
       ld8(object+31)!=255) return 0;

    // Type 20 is a right-aligned stock decimal (119A94, all ten glyphs
    // have 12px source advance). No number packets, tint or anchor change.
    const auto value=ld32(pair.number+16);
    if(value>(pair.suffix || pair.price ? 99999999u : 99u))return 0;
    int digits=1;
    for(auto d=value;d>=10;d/=10)++digits;
    const int label_x=std::int16_t(ld16(w+4)), label_y=std::int16_t(ld16(w+6));
    const int number_x=std::int16_t(ld16(pair.number+4));
    const int base_x=int(c.r[22].w[0]),base_y=int(c.r[30].w[0]);
    constexpr int ox=coordinates::gs_origin_x*16,oy=coordinates::gs_origin_y*16;
    if((base_x|base_y)&15 || base_x<ox || base_y<oy ||
       base_x>ox+(coordinates::width-pair.panel_width)*16 || base_y>oy+coordinates::height*16 ||
       int(ld32(object+8))!=base_x+16*label_x || int(ld32(object+12))!=base_y+16*label_y)
        return 0;
    const int x=(base_x-ox)/16, y=(base_y-oy)/16+label_y;
    const int right=pair.suffix ? pair.panel_width-5 : number_x-shop_digit_width*digits-shop_label_gap;
    const int left=pair.suffix ? std::max(label_x,number_x+shop_label_gap) : label_x;
    // Reject a substituted layout without enough space for a readable label.
    if(left<4 || right-left<16 || y<0 || y+24>coordinates::height) return 0;

    const auto index=find_source(pair.source);
    if(index>=state.targets.size())return 0;
    const auto &t=state.targets[index];
    const auto count=t.ordinary.size();
    std::array<char32_t,12> text{};
    if(t.external || t.format || !t.controls.empty() || !count ||
       count>text.size() || t.target.size()!=2*count+1 || !equal(pair.source,t.original))
        return 0;
    for(std::size_t i=0;i<count;++i) {
        text[i]=at1_text::translated_glyph_scalar(std::uint16_t(t.target[2*i]*256+t.target[2*i+1]));
        if(!text[i])return 0;
    }
    const auto submit=ui::submitter.load();
    const auto alpha=ld8(object+19);
    if(!submit || !label_font_ready() || !alpha || alpha>128)return 0;
    const auto color=retail_rgb(ld8(object+16))|(retail_rgb(ld8(object+17))<<8)|(retail_rgb(ld8(object+18))<<16);
    ui::Canvas canvas;
    if(!prepare_label({text.data(),count},ui::LabelRole::inventory_translation,
                      (x+left)*16,y*16,{x+left,y,x+right,y+24},color,alpha,canvas) ||
       canvas.height<7)return 0;
    canvas.visual_owner={ui::VisualProducer::menu_label,w,pair.index};
    require(submit(canvas),"owned Shop number label submission refused");
    c.pc=menu_draw_caller;
    return 2;
}
} // namespace

int draw_menu_label(Cpu &c,std::span<const MenuLabel> main,std::span<const MenuLabel> system,
                    std::span<const MenuLabel> items_names,std::span<const MenuCodepoint> pairs) {
    constexpr unsigned caller=menu_draw_caller, widget_frame=2224, list_frame=48, pixel_frame=16;
    if(c.r[31].d[0]!=caller) return 0;
    const auto sp=c.r[29].w[0], w=c.r[21].w[0], ctx=c.r[23].w[0];
    if(c.r[28].d[0]!=0xa7ea70 || c.r[29].d[0]!=sp || c.r[21].d[0]!=w || c.r[23].d[0]!=ctx ||
       !span(sp,widget_frame+list_frame+pixel_frame+72) || !span(w,48)) return 0;
    if(const auto shop=draw_shop_number_label(c,sp,w,ctx))return shop;
    const auto widget_return=ld64(sp+2216);
    if(widget_return==0x116480) return draw_inventory_name(c,pairs,sp,w,ctx);
    if(widget_return!=0x1163f4) return 0;
    const bool context_ok=!(ctx&15u) && span(ctx,104);
    if(ld64(sp+2256)==0x2c09b8) {
        // The field menu's party grid and the Items target grid share the same
        // mode-0 card producer. Keep the distinct owners above the grid frame.
        // Each frame saves its caller's r17: list -> card -> grid -> context.
        const auto object=sp+464;
        if(!span(sp,2528) || ld64(sp+2464)!=0x2c18f4) return 0;
        const auto card=ld64(sp+2232), grid=ld64(sp+2408);
        if(grid>=kRamSize || !span(std::uint32_t(grid),42900) || (grid&15) ||
           card<grid+16 || card>=grid+16+8*5360 || (card-grid-16)%5360 ||
           w!=card+308 || !ld8(card+13) || ld16(card+104)!=0 || ld16(w+12)!=15 ||
           ld32(card+212)!=0x411020 || ld32(card+228)!=192 || ld32(card+232)!=94 ||
           ld32(w+4)!=0x00090011 || ld32(w+16) || ld32(w+20) ||
           (c.r[5].d[0]!=object || c.r[4].d[0]!=ctx)) return 0;
        const auto grid_return=ld64(sp+2520);
        if(grid_return==0x2bf694) {
            // 0x2bf4ec stores its 44848-byte field owner at its own SP, using
            // the embedded grid at +1584 and the original field draw context.
            const auto field=sp+2528;
            const auto count=ld16(grid+42896);
            if(!span(field,44848) || grid!=field+1584 || ld64(sp+2496)!=field ||
               ctx!=0xade9c0 || ld64(sp+2488)!=ctx || count>8 || card>=grid+16+count*5360)
                return 0;
        } else if(grid_return!=0x2c22d4 || !span(sp,2552) || ld64(sp+2544)!=0x327d34) {
            return 0;
        }
        const unsigned actor=ld16(card+112),source=ld32(w+24);
        const auto name=db::actor_names.find(live_database(),actor);
        if(actor>=items_names.size() || !name || name->text()!=source || items_names[actor].source!=source ||
           ld32(object)!=source || !context_ok || static_cast<std::int32_t>(ld32(ctx+100))<0) return 0;
        const auto x=ld32(card+52), y=ld32(card+56);
        if(x<1728*16 || x>(1728+640-192)*16 || y<1824*16 || y>(1824+448-94)*16 ||
           ld32(object+8)!=x+17*16 || ld32(object+12)!=y+9*16 ||
           ld8(object+4)!=16 || ld16(object+22)!=18*16 || ld16(object+24)!=18*16 ||
           !ld8(object+19)) return 0;
        require(ui::submitter.load() && label_font_ready(),"owned native actor label renderer is unavailable");
        const int left=int(x/16)-1728,top=int(y/16)-1824;
        require(menu_canvas(items_names[actor],pairs,object,w,ui::LabelRole::actor_name,
                                       {left,top,left+192,top+94}, actor<label_edits.actor.size()
                                           ? std::u32string_view(label_edits.actor[actor]) : std::u32string_view{}),
                "owned native actor label draw refused");
        c.r[31].d[0]=caller;c.pc=caller;return 2;
    }
    if(ld64(sp+widget_frame+32)!=0x11907c) return 0;
    const auto outer=ld64(sp+widget_frame+list_frame);
    if(context_ok && outer==0x2bedf4 && static_cast<std::int32_t>(ld32(ctx+100))>=0 &&
       (w==choice_caption || w==travel_shadow || w==travel_face))
        return draw_choice_label(c,sp,w,ctx,main);
    const bool field=outer==0x2bedf4 && ld16(w+12)==15;
    const bool base_system=outer==0x11e4e8 && ld16(w+12)==16 &&
        ld64(sp+widget_frame+list_frame+pixel_frame+16)==0x11e430 &&
        ld64(sp+widget_frame+list_frame+pixel_frame+32+16)==0x2cda90;
    if(!field && !base_system) return 0;
    const auto labels=field?main:system;
    const auto object=sp+(field?464:656), source=ld32(w+24);
    const auto label=std::find_if(labels.begin(),labels.end(),[=](const auto &v){return v.source==source;});
    if(label==labels.end() || ld32(object)!=source ||
       (c.r[5].d[0]!=object || c.r[4].d[0]!=ctx)) return 0;
    if(!context_ok || static_cast<std::int32_t>(ld32(ctx+100))<0) return 0;
    require(ui::submitter.load() && label_font_ready(),"owned native menu renderer is unavailable");
    const auto row=std::size_t(label-labels.begin());
    const auto edit=field ? (row<label_edits.field.size() ? std::u32string_view(label_edits.field[row])
                                                         : std::u32string_view{}) : system_label_edit(source);
    const int wide_dx=field && at1_crafting_pointer::field_menu_row(
        guest_source_ram(),sp,w)
        ? ::at1::ui_coordinates::source::left_dock_delta() : 0;
    // Every field-menu action is an authored row in the same reused type-15
    // widget. Using its semantic row avoids associating retained ink with
    // another action when a row is absent or drawn in a new order. System
    // values keep their widget identity: a changed value is the same owner.
    const unsigned visual_part=field?unsigned(row)+1u:0u;
    require(menu_canvas(*label,pairs,object,w,field?ui::LabelRole::menu_item:ui::LabelRole::setting_value,
                                   {0,0,coordinates::width,coordinates::height},edit,wide_dx,visual_part),
            "owned native menu draw refused");
    c.r[31].d[0]=caller;c.pc=caller;return 2;
}

} // namespace ps2::at1_ui_text
