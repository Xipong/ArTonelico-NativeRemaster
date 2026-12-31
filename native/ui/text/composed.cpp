#include "internal.hpp"
#include "../../at1_crafting_pointer.hpp"
#include "ps2/memory.hpp"
#include <algorithm>

namespace ps2::at1_ui_text::detail {
constexpr RecipeEdge recipe_edges[]={
    {0x313c10,0x8dc50024,0x313c28,18,1},{0x3151c8,0x03a0382d,0x3151e0,20,2},
    {0x314514,0x24a5fa50,0x314544,17,1},
    {0x315054,0x27a80020,0x315128,20,3},{0x315114,0x27a90020,0x315128,20,4},
    {0x317120,0x27a80020,0x3171f4,20,3},{0x3171e0,0x27a90020,0x3171f4,20,4},
    {0x315810,0x24a5fbd8,0x315834,21,1},
    {0x3145e4,0x24a5fa78,0x3145ec,18,1},{0x3167f4,0x24a5fa78,0x3167fc,19,1},
};
const RecipeEdge *recipe_edge(std::uint32_t pc) {
    for(const auto &edge:recipe_edges)if(edge.pc==pc)return &edge;
    return nullptr;
}
bool speaker_message(const RecipeEdge &e) {return e.pc==0x313c10 || e.pc==0x3151c8;}
bool speaker_format(unsigned owner,const Target &format,unsigned slots) {
    if(!span(owner,0x2f516))return false;
    const unsigned row=std::int16_t(ld16(owner+0x2f514))+1;
    // Both producers use the same nine-column table. Column zero names
    // the missing recipe, column seven adds the number actually made.
    const auto speaker=db::recipe_speakers.find(live_database(),row);
    return speaker && row==format.recipe_speaker && (slots==1?speaker->missing():speaker->made())==format.source;
}
bool recipe_call_binding(const RecipeEdge &e) {
    if(ld32(e.pc)!=0x0c0f5a46 || ld32(e.pc+4)!=e.delay)return false;
    if(speaker_message(e))
        return (e.slots==1 ? ld32(0x313bdc)==0x0c0b6079 && ld32(0x313c18)==0xae116b64 :
                ld32(0x315180)==0x0c04c1f9 && ld32(0x315194)==0x0c0b6079 &&
                ld32(0x3151c4)==0x8dc50040 && ld32(0x3151d0)==0xae306b64) &&
               ld32(e.retire-8)==0x0c04f30e && ld32(e.retire-4)==0x2405000a &&
               ld32(0x13cc9c)==0x01e0f809 && ld32(0x31598c)==0x0c04fd30 &&
               ld32(0x13f4cc)==0x0c04fd11 && ld32(0x13f4a4)==0x0c04fb62;
    if(e.retire==0x314544)
        return ld32(0x3144f4)==0x0c0b5df3 && ld32(0x31453c)==0x0c04fcf0;
    if(e.retire==0x315834)
        return ld32(0x31581c)==0xae306b64 && ld32(0x31582c)==0x0c04fd38 &&
               ld32(0x13f4a4)==0x0c04fb62 && ld32(0x13f4f0)==0x0c04fd11;
    if(e.delay==0x24a5fa78)
        return ld32(e.retire+4)==0xadf07e78 && ld32(0x116560)==0xae320000 &&
               ld32(0x117638)==0x0c04c8cf && ld32(0x312d94)==0x0c0478f5;
    return ld32(e.retire-8)==0x0c04f30e && ld32(0x315b74)==0x0c04fcf0 && ld32(0x13cc9c)==0x01e0f809;
}
bool recipe_plain_name(const Bytes &b) {
    if(b.size()<3 || !(b.size()&1))return false;
    for(std::size_t i=0;i+1<b.size();i+=2)if(b[i]<0x80)return false;
    return true;
}
Bytes recipe_number(std::uint32_t pointer,unsigned max_digits) {
    if(!span(pointer,2*(max_digits+1)+1))return {};
    Bytes b;
    if(ld16(pointer)==0x5b81){b={0x81,0x5b};pointer+=2;}
    for(unsigned digits=0;digits<max_digits;++digits,pointer+=2) {
        const auto hi=ld8(pointer),lo=ld8(pointer+1);
        if(hi!=0x82 || lo<0x4f || lo>0x58)return {};
        b.insert(b.end(),{hi,lo});
        if(!ld8(pointer+2)){b.push_back(0);return b;}
    }
    return {};
}
Bytes recipe_quality(std::uint32_t pointer) {
    constexpr std::array<std::uint8_t,4> low{0x62,0x61,0x60,0x72}; // Ｃ, Ｂ, Ａ, Ｓ
    if(pointer<0xa5f940 || pointer>0xa5f958 || (pointer-0xa5f940)%8)return {};
    const auto i=(pointer-0xa5f940)/8;
    const auto grade=db::recipe_grades.find(live_database(),i);
    if(!grade || grade->text()!=pointer || ld16(pointer)!=(low[i]*256+0x82) || ld8(pointer+2))return {};
    return {0x82,low[i],0};
}
Bytes recipe_expand(const Bytes &format,std::span<const Bytes *const> slots,std::size_t limit,char spec='s') {
    Bytes bytes;std::size_t slot=0;
    for(std::size_t at=0;at<format.size()-1;) {
        if(format[at]=='%' && format[at+1]==spec) {
            if(slot>=slots.size())return {};
            const auto &operand=*slots[slot++];
            if(operand.empty() || bytes.size()+operand.size()>limit)return {};
            bytes.insert(bytes.end(),operand.begin(),operand.end()-1);at+=2;
        } else {
            bytes.push_back(format[at++]);
            if(bytes.back()>=0x80)bytes.push_back(format[at++]);
            if(bytes.size()>=limit)return {};
        }
    }
    if(slot!=slots.size())return {};
    bytes.push_back(0);return bytes;
}
void capture_recipe_message(const Cpu &c,const RecipeEdge &e) {
    // Exact call after its delay slot. No guest write: the formatter still
    // receives, returns and stores all of its original operands and bytes.
    const bool heading=e.delay==0x24a5fa78;
    const auto owner=c.r[e.owner_register].w[0],sp=c.r[29].w[0],source=c.r[4].w[0],fmt=c.r[5].w[0];
    if(heading || (state.heading.source && source==state.heading.source)){state.heading={};state.heading_ready=false;}
    auto &pending=heading?state.heading:state.recipe;
    pending={};
    const auto offset=e.pc==0x314514?0x2f5aau:0x2f52au;
    const auto mix=e.slots==3;
    if(state.mode!=at1_text::Mode::present || !state.proportional || c.r[28].w[0]!=0xa7ea70 ||
       c.r[31].w[0]!=e.pc+8 || !span(owner,offset+1) || source!=owner+offset || !span(sp,64) ||
       (!speaker_message(e) && recipe_slots(fmt)!=e.slots) || !recipe_call_binding(e))return;
    if((e.pc==0x314514 && fmt!=0xa5fa50) || (e.pc==0x315810 && fmt!=0xa5fbd8))return;
    if(heading && fmt!=0xa5fa78)return;
    const auto name_slot=e.slots<=2?0u:mix?1u:2u;
    const auto format=find_source(fmt),name=find_source(c.r[6+name_slot].w[0]);
    if(format==state.targets.size() || name==state.targets.size())return;
    const auto &t=state.targets[format],&n=state.targets[name];
    if(speaker_message(e) && (!speaker_format(owner,t,e.slots) || c.r[6].d[0]!=c.r[2].d[0]))return;
    if(e.pc==0x315810) {
        // 3157f0 resolves the selected name, NOT necessarily the base item.
        // Follow the returned variant field without repeating the recipe scan.
        const auto selected=db::retail::recipe_variant_at(live_database(),c.r[15].w[0]+8);
        if(selected && (selected->recipe.product()!=std::int16_t(ld16(owner+0x2f08a)) ||
                        selected->recipe.variant_name(selected->number)!=n.source))return;
    }
    if(t.external || t.format!=e.slots || n.external || n.format || !n.controls.empty() ||
       !recipe_plain_name(n.original) || !recipe_plain_name(n.target))return;
    std::array<const Bytes *,4> args{};
    Bytes amount,quality,count;
    if(e.slots==2) {
        // 31fcf8 returns a signed halfword; 1307e4 writes its fullwidth
        // representation at SP. The formatter receives that pointer in A3.
        if(c.r[7].w[0]!=sp)return;
        count=recipe_number(sp,5);args[1]=&count;
    } else if(e.slots>2) {
        // 1307E4 writes already formatted zenkaku decimal; the quality table
        // supplies a fullwidth score. Those bytes are shared, not recomputed.
        if(c.r[6+e.slots-1].w[0]!=sp+32 || (!mix && c.r[6].w[0]!=sp))return;
        if(!mix){amount=recipe_number(sp,10);args[0]=&amount;}
        quality=recipe_quality(c.r[6+(mix?0:1)].w[0]);args[mix?0:1]=&quality;
        count=recipe_number(sp+32,3);args[e.slots-1]=&count;
    }
    args[name_slot]=&n.original;
    auto jp=recipe_expand(t.original,std::span(args).first(e.slots),234);
    args[name_slot]=&n.target;
    auto ru=recipe_expand(t.target,std::span(args).first(e.slots),4096);
    if(jp.empty() || ru.empty())return;
    pending={owner,sp,source,e.retire,e.pc,format,name,std::move(jp),std::move(ru)};
}
void commit_recipe_heading(const Cpu &c,std::uint32_t pc) {
    const auto &h=state.heading;
    if(h.retire!=pc || !h.owner)return;
    const auto &edge=*recipe_edge(h.producer);
    state.heading_ready=h.sp==c.r[29].w[0] && h.owner==c.r[edge.owner_register].w[0] &&
        c.r[16].w[0]==h.source && c.r[2].w[0]==h.jp.size()-1 && recipe_call_binding(edge) && equal(h.source,h.jp);
    if(!state.heading_ready)state.heading={};
}
bool draw_composed_heading(const Cpu &c,std::uint32_t o,std::uint32_t source,
                           std::size_t row,Bytes bytes,unsigned max_width,
                           std::span<const std::uint8_t> original={},unsigned shared_cell=0);

bool draw_recipe_heading(const Cpu &c,std::uint32_t o,const RecipeMessage &h) {
    // All four type-16 headings immediately follow their type-25 plate.
    // The compact panels place the anchor slightly left of its midpoint.
    const auto widget=c.r[21].w[0],plate=widget-48;
    const int center=int(ld16(widget+4))-int(ld16(plate+4));
    const auto width=ld32(plate+16);
    if(ld16(plate+12)!=25 || width!=284 || center<=0 || unsigned(center)>=width)return false;
    const auto half=std::min(unsigned(center),width-unsigned(center));
    return draw_composed_heading(c,o,h.source,h.format,h.ru,2*half*16,h.jp);
}

// 2c58fc uses a formatted category only for consumables. Follow the
// original subtype dispatch tables to reject a stale card after scrolling.
static unsigned item_category_operand(unsigned id) {
    const auto database=live_database();
    const auto item=db::usable_items.find(database,id);
    if(!item || !db::usable_family_matches(database) || ld32(0xa3c044)!=0x2d86f4)return 0;
    switch(item->category()) {
    case 0:return 0xa794c0; // recovery
    case 2:return 0xa2d178; // field
    case 3:return 0xa794d0; // cards
    case 1:break;
    default:return 0;
    }
    const auto subtype=item->subtype(),effect=item->effect();
    if(subtype>=10)return 0;
    switch(ld32(0xa2d184+4*subtype)) {
    case 0x2c59c8:return 0xa2d158;
    case 0x2c5998:return effect==76?0xa2d158:0xa794c0;
    case 0x2c59ec:
        if(effect>=33)return 0xa2d168;
        switch(ld32(0xa2d1ac+4*effect)) {
        case 0x2c5a14:return 0xa794c8;
        case 0x2c5a38:return 0xa2d168;
        }
    }
    return 0;
}

bool begin_item_category(const Cpu &c,unsigned o) {
    constexpr unsigned widget=0x421e30,format=0xa2d128;
    if(c.r[21].w[0]!=widget || o!=c.r[29].w[0]+656 || state.mode!=at1_text::Mode::present)return false;
    const auto detail=item_detail_owner(c),source=detail+116;
    if(!detail || ld32(widget)!=0xc265b0 || ld32(widget+4)!=0x00700063 || ld32(widget+12)!=16 ||
       ld32(widget+24)!=source || ld32(o)!=source || ld32(0x890f04)!=format ||
       ld32(0x2c5a9c)!=0x0c0f5a46 || ld32(0x2c5ab0)!=0xadcf0528)return false;
    const auto row=find_source(format),operand=find_source(item_category_operand(ld16(detail+100)));
    if(row==state.targets.size() || operand==state.targets.size())return false;
    const auto &f=state.targets[row],&name=state.targets[operand];
    if(f.external || f.format!=1 || name.external || name.format || !name.controls.empty() ||
       !equal(f.source,f.original) || !equal(name.source,name.original))return false;
    const std::array jp{&name.original},ru{&name.target};
    const auto original=recipe_expand(f.original,jp,128);
    if(original.empty() || !equal(source,original))return false;
    return draw_composed_heading(c,o,source,row,recipe_expand(f.target,ru,511),160*16,original);
}

bool begin_recipe_heading(const Cpu &c,std::uint32_t o) {
    if(!state.heading_ready || c.r[31].w[0]!=0x117640 || c.r[21].w[0]!=0x427e60)return false;
    const auto sp=c.r[29].w[0];const auto &h=state.heading;
    if(!span(sp,2344) || o!=sp+656 || ld64(sp+2216)!=0x1163f4 || ld64(sp+2256)!=0x11907c ||
       ld64(sp+2272)!=0x11e4e8 || ld64(sp+2288)!=h.owner+0x2ebcc || ld64(sp+2304)!=0x11e430 ||
       ld64(sp+2336)!=0x312d9c || ld16(0x427e6c)!=16)return false;
    const auto &t=state.targets[h.format],&n=state.targets[h.name];
    if(ld32(0x427e78)!=h.source || ld32(o)!=h.source || !equal(h.source,h.jp) ||
       !equal(t.source,t.original) || !equal(n.source,n.original)) {
        state.heading={};state.heading_ready=false;return false;
    }
    return recipe_call_binding(*recipe_edge(h.producer)) && draw_recipe_heading(c,o,h);
}
// These three crafting panels format a fresh heading just before drawing
// their own type-16 widget. The main recipe heading has a different lifetime.
bool crafting_heading_binding(const CraftingHeadingEdge &e) {
    return ld32(e.call)==0x0c0f5a46 && ld32(e.call+4)==(0x24a50000|(e.format&0xffff)) &&
        ld32(e.call+8)==(0x26100000|((e.widget-96)&0xffff)) && ld32(e.call+12)==0xae110078 &&
        ld32(e.draw_return-8)==0x0c046418 && ld32(0x119074)==0x0c0458ec &&
        ld32(0x1163ec)==0x0c045962 && ld32(0x116560)==0xae320000 && ld32(0x117638)==0x0c04c8cf;
}
void capture_crafting_heading(const Cpu &c,const CraftingHeadingEdge &e) {
    state.crafting_heading={};
    const auto owner=c.r[18].w[0],sp=c.r[29].w[0],source=c.r[4].w[0];
    if(state.mode!=at1_text::Mode::present || !state.proportional || c.r[28].w[0]!=0xa7ea70 ||
       c.r[31].w[0]!=e.call+8 || !span(owner,e.source_offset+1) ||
       source!=owner+e.source_offset || source!=c.r[17].w[0] || c.r[5].w[0]!=e.format ||
       (sp&15) || !span(sp,64) || !crafting_heading_binding(e))return;
    const auto format=find_source(e.format),name=find_source(c.r[6].w[0]);
    if(format==state.targets.size() || name==state.targets.size())return;
    const auto &t=state.targets[format],&n=state.targets[name];
    if(t.external || t.format!=1 || n.external || n.format || !n.controls.empty() ||
       !recipe_plain_name(n.original) || !recipe_plain_name(n.target))return;
    const std::array jp_args{&n.original},ru_args{&n.target};
    auto jp=recipe_expand(t.original,jp_args,234);
    auto ru=recipe_expand(t.target,ru_args,512);
    if(!jp.empty() && !ru.empty())
        state.crafting_heading={owner,sp,source,e.draw_return,e.call,format,name,std::move(jp),std::move(ru)};
}
bool begin_crafting_heading(const Cpu &c,std::uint32_t o) {
    const auto &h=state.crafting_heading;
    const auto sp=c.r[29].w[0];
    if(!h.owner || c.r[31].w[0]!=0x117640 || !span(sp,2288) || o!=sp+656 ||
       h.sp!=sp+2288 || ld64(sp+2216)!=0x1163f4 || ld64(sp+2240)!=h.owner ||
       ld64(sp+2256)!=0x11907c || ld64(sp+2272)!=h.retire)return false;
    for(const auto &e:crafting_headings)
        if(h.producer==e.call && c.r[21].w[0]==e.widget && ld16(e.widget+12)==16) {
            auto witness=std::move(state.crafting_heading);
            state.crafting_heading={};
            const auto &t=state.targets[witness.format],&n=state.targets[witness.name];
            return ld32(e.widget+24)==witness.source && ld32(o)==witness.source &&
                crafting_heading_binding(e) && equal(witness.source,witness.jp) &&
                equal(t.source,t.original) && equal(n.source,n.original) &&
                draw_recipe_heading(c,o,witness);
        }
    return false;
}
namespace {
constexpr unsigned salon_scratch=0x897670, salon_table=0x897048;
constexpr unsigned salon_prices[]={0xa3de00,0xa3dfd0,0xa3e1c8,0xa3e3d0};
bool salon_code() {
    return ld32(0x2df5d4)==0x0c04c9fd && ld32(0x2df5d8)==0x03a0202d &&
           ld32(0x2df5fc)==0x8de50018 && ld32(0x2df600)==0x0c0f5a46 &&
           ld32(0x2df604)==0x03a0302d && ld32(0x2df6c8)==0x0c04fcf0 &&
           ld32(0x2df6cc)==0x240a0001 && ld32(0x13f3c0)==0x27bdfff0;
}
bool salon_kind(unsigned owner,unsigned kind) {
    return kind<std::size(salon_prices) && span(owner,0x87a) &&
           ld16(owner+0x878)==kind && ld32(salon_table+0x4c*kind+0x18)==salon_prices[kind];
}
}
void salon_price_observe(const Cpu &c,unsigned pc) {
    auto &pending=state.salon_price;
    const auto sp=c.r[29].w[0],owner=c.r[18].w[0];
    if(pc==0x2df6d0) {
        if(pending.cpu==&c && pending.sp==sp)pending={};
        return;
    }
    if(pc==0x2df6c8) {
        if(pending.cpu!=&c || pending.sp!=sp || pending.owner!=owner || pending.jp.empty() || pending.ru.empty() ||
           !salon_kind(owner,pending.kind) || !salon_code() ||
           c.r[4].d[0]!=salon_scratch || c.r[5].d[0]!=1 ||
           c.r[10].d[0]!=1 || c.r[31].d[0]!=0x2df6d0 || !equal(salon_scratch,pending.jp))
            pending={};
        else pending.enqueued=true;
        return;
    }
    if(pc==0x2df5d4) {
        pending={};
        if(state.mode!=at1_text::Mode::present || !state.proportional ||
           c.r[28].d[0]!=0xa7ea70 || c.r[31].d[0]!=0x2df5dc || c.r[4].d[0]!=sp ||
           (sp&15) || !span(sp,64) || !span(owner,0x87a) || !salon_code() ||
           c.r[5].d[0]>0x7fffffffu)return;
        const auto kind=ld16(owner+0x878);
        if(salon_kind(owner,kind))pending={&c,owner,sp,kind,c.r[5].w[0],0,{},{},false};
        return;
    }
    auto amount_witness=std::move(pending);pending={};
    if(amount_witness.cpu!=&c || amount_witness.sp!=sp || amount_witness.owner!=owner ||
       state.mode!=at1_text::Mode::present || !state.proportional ||
       c.r[28].d[0]!=0xa7ea70 || c.r[31].d[0]!=0x2df608 || c.r[4].d[0]!=salon_scratch ||
       c.r[6].d[0]!=sp || !span(sp,64) || (sp&15) || !span(owner,0x87a) || !salon_code())return;
    const auto kind=ld16(owner+0x878);
    if(kind!=amount_witness.kind || !salon_kind(owner,kind) || c.r[5].d[0]!=salon_prices[kind])return;
    const auto row=find_source(salon_prices[kind]);
    if(row==state.targets.size())return;
    const auto &t=state.targets[row];
    if(t.external || t.format!=1 || !equal(t.source,t.original))return;
    const auto price=recipe_number(sp,10);
    if(price.empty() || price[0]!=0x82)return;
    std::uint64_t value=0;
    for(std::size_t i=1;i<price.size();i+=2)value=value*10+price[i]-0x4f;
    if(value!=amount_witness.amount)return;
    const std::array<const Bytes*,1> slots{&price};
    auto jp=recipe_expand(t.original,slots,234);
    auto ru=recipe_expand(t.target,slots,234);
    if(jp.empty() || ru.empty())return;
    pending={&c,owner,sp,kind,amount_witness.amount,row,std::move(jp),std::move(ru),false};
}

std::size_t take_salon_price(const Cpu &c,unsigned source,Bytes &jp,Bytes &ru) {
    auto &p=state.salon_price;
    const auto none=state.targets.size();const auto sp=c.r[29].w[0];
    if(source!=salon_scratch || p.cpu!=&c || !p.enqueued || sp+128!=p.sp ||
       !span(sp,128) || ld64(sp+48)!=p.owner || ld64(sp+104)!=0x13f3d8 ||
       ld64(sp+112)!=0x2df6d0 || !copy_frame(c))return none;
    auto witness=std::move(p);p={};
    if(witness.row>=none || !salon_kind(witness.owner,witness.kind) || !salon_code() ||
       !equal(salon_scratch,witness.jp))return none;
    const auto &t=state.targets[witness.row];
    if(!equal(t.source,t.original))return none;
    jp=std::move(witness.jp);ru=std::move(witness.ru);return witness.row;
}

// Rirura formats an offer at SP, then immediately passes it to 13f3c0.
// The popup prologue saves the number pointer, format, count and menu
// owner (s0..s3). All four operands are still live at the stock copy.
std::size_t take_procurement_copy(const Cpu &c,unsigned source,Bytes &jp,Bytes &ru) {
    const auto none=state.targets.size();
    const auto sp=c.r[29].w[0];
    if(source!=sp+128 || !span(sp,128+320) || !copy_frame(c) ||
       ld64(sp+104)!=0x13f3d8 || ld64(sp+112)!=0x2daa4c ||
       ld32(0x2da9fc)!=0x0c04c9fd || ld32(0x2daa0c)!=0x0c0f5a46 ||
       ld32(0x2daa44)!=0x0c04fcf0 || ld64(sp+32)!=source+256)return none;
    const auto owner=ld64(sp+56),format=ld64(sp+40);
    if(owner>=kRamSize || !span(unsigned(owner),1038) || ld16(owner+1036)!=0)return none;
    const auto at=std::ranges::find(procurement_formats,format);
    if(at==procurement_formats.end() || ld32(0x896f28+4*(at-procurement_formats.begin()))!=format)return none;
    const auto row=find_source(*at);
    if(row==none)return none;
    const auto &t=state.targets[row];
    if(t.external || t.format!=1 || !equal(t.source,t.original))return none;
    // 1846f0 selects four counts from 6ed650. Their sum ranges from 1 to 13.
    const auto count=recipe_number(source+256,2);
    if(count.empty() || count.front()!=0x82 || count[1]==0x4f)return none;
    unsigned value=0;
    for(std::size_t i=1;i<count.size();i+=2)value=10*value+count[i]-0x4f;
    if(value>13 || value!=ld64(sp+48))return none;
    const std::array<const Bytes*,1> slots{&count};
    auto original=recipe_expand(t.original,slots,234);
    if(original.empty() || !equal(source,original))return none;
    auto translated=recipe_expand(t.target,slots,4096);
    if(translated.empty())return none;
    jp=std::move(original);ru=std::move(translated);return row;
}

// 30894c builds a list in the caller's stack frame, then formats the
// actor and that list into the result object's popup buffer. Mode 11
// displays it synchronously, while both original buffers are still live.
std::size_t take_learned_skills(const Cpu &c,unsigned source,Bytes &jp,Bytes &ru) {
    const auto none=state.targets.size();
    const auto sp=c.r[29].w[0];
    if(!span(sp,192+256) || ld64(sp+104)!=0x13f408 || ld64(sp+112)!=0x308ccc ||
       ld64(sp+136)!=0x13cca4 || ld64(sp+176)!=0x308a48 || !copy_frame(c) ||
       ld32(0x3089c0)!=0x0c0f5a46 || ld32(0x3089f4)!=0x0c0f5a46 ||
       ld32(0x308a34)!=0x0c0f5a46 || ld32(0x308a40)!=0x0c04f30e ||
       ld32(0x13cc9c)!=0x01e0f809 || ld32(0x308cc4)!=0x0c04fcf9)return none;
    const auto owner=ld64(sp+160),actor=ld64(sp+72),level=ld64(sp+152);
    if(owner>=kRamSize || !span(unsigned(owner),58657+234) || source!=owner+58657 ||
       ld64(sp+128)!=owner || ld32(owner+8)!=owner || ld16(owner)!=11 ||
       ld32(owner+32+11*4)!=0x308c90 || actor>=db::actor_names.count || level>100)return none;
    const unsigned skills=0xd03c70+228*unsigned(actor)+88;
    if(ld64(sp+168)!=skills)return none;

    // Reuse the catalog's exact C-string identities for every operand.
    // Rebuild both languages in parallel. No guest text is replaced here.
    auto lookup=[](unsigned address,unsigned slots)->const Target * {
        const auto row=find_source(address);
        if(row==state.targets.size())return nullptr;
        const auto &t=state.targets[row];
        if(t.external || t.format!=slots || !equal(address,t.original) ||
           (!slots && !t.controls.empty()))return nullptr;
        return &t;
    };
    const auto database=live_database();
    const auto actor_name=db::actor_names.find(database,unsigned(actor));
    if(!actor_name)return none;
    const auto *person=lookup(actor_name->text(),0);
    const auto *message=lookup(learned_skills,2);
    if(!person || !message)return none;
    Bytes original,list;
    for(unsigned slot=skills;slot<skills+9*12;slot+=12) {
        const auto id=ld16(slot);
        const auto record=ld32(slot+4);
        if(!record || (id&0x8000) || ld8(slot+8))continue;
        const auto skill=db::skills.find(database,id);
        if(!skill || !skill->fields.matches(record))return none;
        if(skill->level()>int(level))continue;
        const auto alternate=skill->alternate_name();
        if(!span(alternate,1))return none;
        const auto *name=lookup(ld8(alternate)?alternate:skill->name(),0);
        const bool first=original.empty();
        const auto *format=lookup(first?first_skill:next_skill,first?1:2);
        if(!format || !name)return none;
        const std::array<const Bytes*,2> args{&original,&name->original},translated{&list,&name->target};
        original=recipe_expand(format->original,std::span(args).subspan(first?1:0),256);
        list=recipe_expand(format->target,std::span(translated).subspan(first?1:0),4096);
        if(original.empty() || list.empty())return none;
    }
    if(original.empty() || !equal(sp+192,original))return none;
    const std::array<const Bytes*,2> args{&person->original,&original},translated{&person->target,&list};
    auto expanded=recipe_expand(message->original,args,234);
    if(expanded.empty() || !equal(source,expanded))return none;
    auto replacement=recipe_expand(message->target,translated,4096);
    if(replacement.empty())return none;
    jp=std::move(expanded);ru=std::move(replacement);return find_source(learned_skills);
}

std::size_t take_recipe_copy(const Cpu &c,std::uint32_t source,Bytes &jp,Bytes &ru) {
    const auto &pending=state.recipe;const auto sp=c.r[29].w[0];
    if(!pending.owner || source!=pending.source || !span(sp,112) || !copy_frame(c))return state.targets.size();
    const auto owner=pending.owner;
    const auto &edge=*recipe_edge(pending.producer);
    if(speaker_message(edge)) {
        // Mode 10 calls 315968 -> 13f4c0 -> 13f444. Unlike the mix
        // popup, it gets the already formatted text from the descriptor.
        if(!span(sp,224) || sp+224!=pending.sp || ld64(sp+104)!=0x13f4ac ||
           ld64(sp+128)!=0x13f4d4 || ld64(sp+144)!=0x315994 || ld64(sp+160)!=owner ||
           ld64(sp+168)!=0x13cca4 || ld64(sp+208)!=pending.retire ||
           ld64(sp+32)!=owner+0x2eb50 || ld32(owner+0x2eb64)!=source ||
           ld16(owner)!=10 || ld32(owner+8)!=owner || ld32(owner+32+10*4)!=0x315968 ||
           !speaker_format(owner,state.targets[pending.format],edge.slots))return state.targets.size();
    } else if(pending.retire==0x314544) {
        if(sp+128!=pending.sp || ld64(sp+40)!=owner || ld64(sp+104)!=0x13f3d8 ||
           ld64(sp+112)!=pending.retire)return state.targets.size();
    } else if(pending.retire==0x315834) {
        if(sp+160!=pending.sp || ld64(sp+104)!=0x13f4ac || ld64(sp+128)!=0x13f4f8 ||
           ld64(sp+144)!=pending.retire || ld64(sp+32)!=owner+0x2eb50 || ld64(sp+72)!=owner ||
           ld32(owner+0x2eb64)!=source)return state.targets.size();
    } else {
        const auto mode=pending.retire==0x315128?11u:10u;
        if(sp+192!=pending.sp || ld64(sp+104)!=0x13f3d8 || ld64(sp+112)!=0x315b7c ||
           ld64(sp+136)!=0x13cca4 || ld64(sp+176)!=pending.retire || ld64(sp+32)!=source ||
           ld64(sp+64)!=owner || ld64(sp+128)!=owner || ld16(owner)!=mode || ld32(owner+8)!=owner ||
           ld32(owner+32+mode*4)!=0x315b3c)return state.targets.size();
    }
    // The matching copy consumes the witness even on refusal; a continuation
    // which skipped publication expires it at the original caller's return.
    auto r=std::move(state.recipe);state.recipe={};
    if(!recipe_call_binding(edge) || !equal(source,r.jp))return state.targets.size();
    const auto &t=state.targets[r.format],&n=state.targets[r.name];
    if(!equal(t.source,t.original) || !equal(n.source,n.original))return state.targets.size();
    jp=std::move(r.jp);ru=std::move(r.ru);return r.format;
}

bool pickup_name(const Target &name) {
    return !name.external && !name.format &&
        std::all_of(name.controls.begin(),name.controls.end(),[](auto &s){return s.starts_with('#');});
}

// Common inventory receipt producer, distinct from field pickup badge
// formatting. Capture its item-name operand before the stock sprintf, then
// consume only the resulting, proven copy. The item/menu state and JP buffer
// are never overwritten by the localized text.
constexpr unsigned receipt_format=0xa2d0b0;
bool receipt_code() {
    return ld32(0x2c5290)==0x27bdfee0 && ld32(0x2c52cc)==0x0c0b6079 &&
        ld32(0x2c52d4)==0x0040302d && ld32(0x2c52d8)==0x03a0202d &&
        ld32(0x2c52dc)==0x3c0500a3 && ld32(0x2c52e0)==0x0c0f5a46 &&
        ld32(0x2c52e4)==0x24a5d0b0 && ld32(0x2c5324)==0x03a0202d &&
        ld32(0x2c533c)==0x0c04fcf0 && ld32(0x2c5340)==0x240a0001;
}
void receipt_observe(const Cpu &c,unsigned pc) {
    auto &p=state.receipt;
    const auto sp=c.r[29].w[0],owner=c.r[17].w[0];
    if(pc==0x2c5344) {
        if(p.cpu==&c && p.sp==sp)p={};
        return;
    }
    if(pc==0x2c533c) {
        if(p.cpu!=&c || p.sp!=sp || p.owner!=owner || !receipt_code() ||
           c.r[31].d[0]!=0x2c5344 || c.r[4].d[0]!=sp || c.r[5].d[0]!=6 ||
           c.r[10].d[0]!=1 || !equal(sp,p.jp))p={};
        else p.enqueued=true;
        return;
    }
    p={};
    if(state.mode!=at1_text::Mode::present || !state.proportional || !receipt_code() ||
       c.r[28].d[0]!=0xa7ea70 || c.r[31].d[0]!=0x2c52e8 || (sp&15) ||
       !span(sp,288) || !span(owner,0x7306) || c.r[4].d[0]!=sp ||
       c.r[5].d[0]!=receipt_format || c.r[6].d[0]!=c.r[2].d[0])return;
    const auto name=c.r[6].w[0];const auto format=find_source(receipt_format),n=find_source(name);
    if(format==state.targets.size() || n==state.targets.size())return;
    const auto &fmt=state.targets[format],&item=state.targets[n];
    if(fmt.external || fmt.format!=1 || !pickup_name(item))return;
    if(item.controls.empty() && (!recipe_plain_name(item.original) || !recipe_plain_name(item.target)))return;
    const std::array<const Bytes*,1> source{&item.original},target{&item.target};
    auto jp=recipe_expand(fmt.original,source,234),ru=recipe_expand(fmt.target,target,4096);
    if(jp.empty() || ru.empty())return;
    p={&c,sp,owner,name,format,std::move(jp),std::move(ru),false};
}
std::size_t take_receipt_copy(const Cpu &c,unsigned source,Bytes &jp,Bytes &ru) {
    auto &p=state.receipt;
    const auto none=state.targets.size();const auto sp=c.r[29].w[0];
    if(p.cpu!=&c || !p.enqueued || source!=p.sp || sp+128!=p.sp ||
       !span(sp,128) || ld64(sp+104)!=0x13f3d8 || ld64(sp+112)!=0x2c5344 || !copy_frame(c))return none;
    auto witness=std::move(p);p={};
    if(!receipt_code() || witness.format!=find_source(receipt_format) || witness.format==none ||
       find_source(witness.name)==none || !equal(source,witness.jp))return none;
    jp=std::move(witness.jp);ru=std::move(witness.ru);return witness.format;
}

// Field pickups keep the retail formatter and both strcpy calls, which
// still execute with their original operands. The only substitution is the
// derived layout consumed by the existing copied-dialogue owner.
struct PickupPopup { unsigned resume, delay; };
struct PickupRoute { unsigned make, offset, make_delay; PickupPopup success, full; };
constexpr PickupRoute pickup_routes[] = {
    {0x1be990,32, 0x0220302d,{0x1be9dc,0x27a40020},{0x1be9a0,0x0220202d}},
    {0x1bebf8,304,0x0200302d,{0x1bed8c,0x27a40130},{0x1bec08,0x0200202d}},
    {0x1c08d4,464,0x0220302d,{0x1c0910,0x27a401d0},{0x1c08e4,0x0220202d}},
    {0x1c8f3c,32, 0x0220302d,{0x1c8f88,0x27a40020},{0x1c8f4c,0x0220202d}},
    {0x1c9068,32, 0x0200302d,{0x1c909c,0x0200202d},{0x1c909c,0x0200202d}},
};
bool pickup_route_binding(const PickupRoute &r) {
    const auto popup=[](const PickupPopup &p) {
        return ld32(p.resume-8)==0x0c066ff5 && ld32(p.resume-4)==p.delay;
    };
    return ld32(r.make-8)==0x0c066fa3 && ld32(r.make-4)==r.make_delay &&
           popup(r.success) && (r.success.resume==r.full.resume || popup(r.full));
}
// Both callers of 2d92cc retain the same authenticated name operand. The
// fixed badges use %s, crystals use IM%02X%s and put the name in A3.
bool capture_badge(const Cpu &c,unsigned pc,PickupMessage &p) {
    const auto sp=c.r[29].w[0],fmt=c.r[5].w[0];
    const bool crystal=pc==0x2d942c;
    if(!span(sp,48) || c.r[31].w[0]!=pc+8 || ld32(pc)!=0x0c0f5a46 ||
       ld32(0x2d92cc)!=0x27bdffd0 || c.r[4].w[0]!=sp+304)return false;
    const auto item=c.r[17].w[0];
    if(item>=db::money_id)return false;
    if(ld64(sp+32)==0x2db0b0 && ld32(0x2db0a8)==0x0c0b64b3) {
        p={};p.cpu=&c;p.sp=sp+48;p.dest=p.sp;p.show=0x2db10c;p.item=item;
    } else if(ld64(sp+32)!=0x19bee0 || ld32(0x19bed8)!=0x0c0b64b3 ||
              p.cpu!=&c || sp+624!=p.sp || item!=p.item)return false;

    if(crystal) {
        constexpr std::string_view hex="0123456789ABCDEF";
        const auto id=c.r[6].w[0];
        const auto row=db::crystals.find(live_database(),item);
        if(!row || fmt!=0xa3c1b0 || ld32(pc+4)!=0x0200302d ||
           !equal(fmt,Bytes{'I','M','%','0','2','X','%','s',0}))return false;
        const auto group=row->slot(),rank=row->rank();
        if(group>3 || !rank || rank>4 || id!=9u+4u*group+rank || c.r[7].w[0]!=row->name())return false;
        p.badge={'I','M',std::uint8_t(hex[id/16]),std::uint8_t(hex[id%16])};
    } else {
        constexpr std::string_view codes[]={"1D","1A","","1B","1C","1E","1F","20","21"};
        if(fmt<0xa796b0 || fmt>0xa796f0 || (fmt&7) || ld32(pc+4))return false;
        const auto code=codes[(fmt-0xa796b0)/8];
        p.badge.clear();
        if(!code.empty())p.badge={'I','M',std::uint8_t(code[0]),std::uint8_t(code[1])};
        auto syntax=p.badge;
        syntax.insert(syntax.end(),{'%','s',0});
        if(!equal(fmt,syntax))return false;
    }
    p.name=c.r[crystal?7:6].w[0];
    return true;
}

void pickup_observe(const Cpu &c,unsigned pc) {
    auto &p=state.pickup;
    const auto sp=c.r[29].w[0],ra=c.r[31].w[0],a0=c.r[4].w[0],a1=c.r[5].w[0];
    if(state.mode!=at1_text::Mode::present || !state.proportional || c.r[28].w[0]!=0xa7ea70) {
        p={};return;
    }
    if(pc==0x19be8c) {
        p={};
        const auto route=std::find_if(std::begin(pickup_routes),std::end(pickup_routes),[&](auto &r){return r.make==ra;});
        if(route==std::end(pickup_routes) || !pickup_route_binding(*route) || sp<0x100000+624 ||
           !span(sp,route->offset+234) || c.r[6].w[0]!=sp+route->offset || a0>db::money_id ||
           !a1 || a1>(a0==db::money_id?0x7fffffffu:99u) || ld32(pc)!=0x27bdfdc0)return;
        p.cpu=&c;p.sp=sp;p.show=route->success.resume;p.full_show=route->full.resume;
        p.dest=c.r[6].w[0];p.item=a0;p.quantity=a1;
        return;
    }
    if(pc==0x2d942c || pc==0x2d94a8) {
        if(!capture_badge(c,pc,p))p={};
        return;
    }
    // A conversation topic uses two independent ELF keys from the same record.
    if(pc==0x1beaac) {
        p={};
        const auto row=c.r[15].w[0];
        if(!span(sp,432) || ra!=pc+8 || ld32(pc)!=0x0c0f5a46 ||
           a0!=sp+176 || a1!=pickup_topic ||
           ld32(pc+4)!=0x8de70018 || row<0x7361b0 || row>=0x7361b0+254*28 ||
           (row-0x7361b0)%28 || ld32(row+24)!=c.r[7].w[0])return;
        const auto speaker=db::actor_names.find(live_database(),ld16(row));
        if(!speaker || speaker->text()!=c.r[6].w[0] || ld32(0x1beb14)!=0x0c066ff5)return;
        p.cpu=&c;p.sp=sp;p.dest=a0;p.show=0x1beb1c;
        p.speaker=c.r[6].w[0];p.name=c.r[7].w[0];
    }
    if(p.cpu!=&c)return;
    if(pc==0x19bef8) {
        // Retail expands %d, then 130934 converts it to fullwidth digits.
        // Match that final copy before allowing the popup to use its layout.
        if(p.item!=db::money_id || sp+576!=p.sp || a0!=sp || a1!=pickup_money || ra!=pc+8 ||
           c.r[6].w[0]!=p.quantity || ld32(pc)!=0x0c0f5a46 || ld32(pc+4)!=0x0220302d ||
           ld32(0x19bf04)!=0x0c04c24d)return;
        const auto f=find_source(a1);
        if(f==state.targets.size() || state.targets[f].format!=1)return;
        Bytes amount;
        for(char digit:std::to_string(p.quantity))amount.insert(amount.end(),{0x82,std::uint8_t(0x4f+digit-'0')});
        amount.push_back(0);
        const std::array<const Bytes*,1> args{&amount};
        p.jp=recipe_expand(state.targets[f].original,args,234,'d');
        p.ru=recipe_expand(state.targets[f].target,args,4096,'d');
        p.format=a1;p.ready=!p.jp.empty() && !p.ru.empty();
        return;
    }
    if(pc==0x19bf4c || pc==0x19bf84 || pc==0x19bf9c ||
       pc==0x1beaac || pc==0x2db0d0) {
        const bool full=pc==0x19bf4c,plural=pc==0x19bf84,topic=pc==0x1beaac;
        const bool field=full || plural || pc==0x19bf9c;
        if(field) {
            const auto format=full?pickup_full:plural?pickup_plural:pickup_single;
            if(sp+576!=p.sp || c.r[19].w[0]!=p.dest || c.r[17].w[0]!=p.quantity ||
               (plural && p.quantity<2) || (!full && !plural && p.quantity!=1) ||
               a0!=sp || a1!=format || c.r[6].w[0]!=sp+256)return;
        } else if(pc==0x2db0d0 && (p.sp!=sp || p.show!=0x2db10c || a0!=sp ||
                  ld32(pc+4)!=0x0240302d || a1!=pickup_delivery || c.r[6].w[0]!=sp+256))return;
        if(ra!=pc+8 || ld32(pc)!=0x0c0f5a46)return;
        const auto f=find_source(a1),n=find_source(p.name);
        if(f==state.targets.size() || n==state.targets.size())return;
        const auto &fmt=state.targets[f],&name=state.targets[n];
        if(fmt.external || fmt.format!=((plural || topic)?2u:1u) || !pickup_name(name))return;
        auto jp_name=p.badge,ru_name=p.badge;
        jp_name.insert(jp_name.end(),name.original.begin(),name.original.end());
        ru_name.insert(ru_name.end(),name.target.begin(),name.target.end());
        if((field || pc==0x2db0d0) && !equal(sp+256,jp_name))return;
        Bytes count;
        std::array<const Bytes*,2> jp{&jp_name,&count},ru{&ru_name,&count};
        if(topic) {
            const auto actor=find_source(p.speaker);
            if(actor==state.targets.size() || !pickup_name(state.targets[actor]))return;
            jp={&state.targets[actor].original,&jp_name};ru={&state.targets[actor].target,&ru_name};
        } else if(plural) {
            if(c.r[7].w[0]!=sp+512 || ld32(0x19bf6c)!=0x0c04c9fd)return;
            count=recipe_number(sp+512,2);
            unsigned quantity=0;
            if(count.empty() || count[0]!=0x82)return;
            for(std::size_t i=1;i<count.size();i+=2)quantity=10*quantity+(count[i]-0x4f);
            if(quantity!=p.quantity)return;
        }
        p.jp=recipe_expand(fmt.original,std::span(jp).first(fmt.format),234);
        p.ru=recipe_expand(fmt.target,std::span(ru).first(fmt.format),4096);
        p.format=a1;
        if(full)p.show=p.full_show;
        if(!field) {
            p.ready=!p.jp.empty() && !p.ru.empty();
            p.popup=p.ready && !topic;
        }
        return;
    }
    if(pc==0x19bfb4) {
        // Original inner sprintf followed by its stock strcpy to caller RAM.
        if(sp+576!=p.sp || p.jp.empty() || p.ru.empty() || ra!=pc ||
           c.r[2].w[0]!=p.dest || ld32(0x19bfac)!=0x0c0f5bd4 ||
           !equal(sp,p.jp) || !equal(p.dest,p.jp))p={};
        else p.ready=true;
        return;
    }
    if(pc==0x19c010) {
        // The 32-byte popup wrapper gets the *same* actor stack buffer.
        if(!p.ready || sp+32!=p.sp || a0!=p.dest || a1!=6 || ra!=0x19c018 ||
           ld64(sp+24)!=p.show || ld32(0x19bfd4)!=0x27bdffe0 || ld32(pc)!=0x0c04fcf0 ||
           !equal(p.dest,p.jp))p={};
        else p.popup=true;
        return;
    }
    if((pc==0x19c018 && sp+32==p.sp) || (pc==p.show && sp==p.sp))p={};
}
std::size_t take_pickup_copy(const Cpu &c,unsigned source,Bytes &jp,Bytes &ru) {
    auto &p=state.pickup;
    const auto sp=c.r[29].w[0];
    const auto none=state.targets.size();
    const bool direct=p.show==0x2db10c;
    const auto frame=direct?128u:160u;
    if(p.cpu!=&c || !p.popup || source!=p.dest || sp+frame!=p.sp || !span(sp,frame) ||
       ld64(sp+104)!=0x13f3d8 || ld64(sp+112)!=(direct?p.show:0x19c018) ||
       (direct?ld32(p.show-8)!=0x0c04fcf0:ld64(sp+152)!=p.show) || !copy_frame(c))return none;
    auto witness=std::move(p);p={};
    const auto fmt=find_source(witness.format);
    if(fmt==none || (witness.format!=pickup_money && find_source(witness.name)==none) ||
       (witness.speaker && find_source(witness.speaker)==none) || !equal(source,witness.jp))return none;
    jp=std::move(witness.jp);ru=std::move(witness.ru);return fmt;
}
// Prefer the same square caption face across the panel. Keep long, indivisible
// runs intact below the compact styles, with an exact half-cell for centering.
static unsigned composed_cell(unsigned limit) {
    for(unsigned cell:{caption_height,14u*16,12u*16})if(cell<=limit)return cell;
    return limit&~1u;
}

bool draw_composed_heading(const Cpu &c,std::uint32_t o,std::uint32_t source,
                           std::size_t row,Bytes bytes,unsigned max_width,
                           std::span<const std::uint8_t> original,unsigned shared_cell) {
    const auto sp=c.r[29].w[0];
    if(!binding() || c.r[28].w[0]!=0xa7ea70 || !state.composed_saved.empty() ||
       state.scopes.size()>=64 || bytes.size()>511 ||
       (!recipe_plain_name(bytes) && !(shared_cell && bytes==Bytes{0})))return false;
    Target draw;draw.source=source;draw.target=std::move(bytes);
    for(std::uint32_t i=0;i+1<draw.target.size();i+=2)draw.ordinary.push_back(i);
    if(!admission(draw,o))return false;
    // The Type 15/16 objects live at SP+464/656. Borrow the disjoint
    // SP+1232 object through the original draw epilogue, including AOT resume.
    draw.pointer=sp+1232;
    Scope scope{sp,o,source,draw.pointer,2160,row,0,true};
    const unsigned stock=ld16(o+22);
    if(ld16(o+24)!=stock)return false;
    unsigned cell=shared_cell;
    if(max_width) {
        const auto units=caption_width(draw,24,false);
        if(!units)return false;
        cell=composed_cell(std::min(stock,max_width*24/units));
    }
    if(!cell || cell>stock || ld32(o+12)>UINT32_MAX-(stock-cell)/2)return false;
    if(cell!=stock) {
        scope.caption_cell=stock;
        scope.caption_anchor=ld32(o+8);
    }
    if(!span(draw.pointer,draw.target.size()))return false;
    const auto *scratch=ram_access_range(draw.pointer,draw.target.size());
    state.composed_saved.assign(scratch,scratch+draw.target.size());
    state.scopes.push_back(scope);
    // Center Type 16 captions with the fitted cell. Retain the original
    // cell in the scope so the stock epilogue restores both cell and anchor.
    if(scope.caption_cell) {
        st16(o+22,cell);
        center_caption_height(state.scopes.back(),cell);
    }
    if(!original.empty())(void)fit_centered_widget(c,draw,original,state.scopes.back());
    copy_to_ram(draw.pointer,draw.target.data(),draw.target.size());
    st32(o,draw.pointer);
    state.composed_draw=std::move(draw);++stats.draws;++stats.matched;state.targets[row].seen=true;
    return true;
}

// The stock song panel copies the first ten Japanese glyphs into one
// buffer and the remainder into the next. Neither widget then carries an
// ELF source pointer. Rejoin only after checking BOTH buffers against the
// selected catalogue record. Lay out the translated whole, not two guessed
// fragments; both stock rows retain their centers and their separate rails.
struct SongDescriptionRows { std::array<Bytes,2> rows; unsigned cell{}; };
SongDescriptionRows song_description_rows(const Target &target,unsigned cell,unsigned upper,unsigned lower) {
    const auto n=target.ordinary.size();
    if(!n || n>255 || target.target.size()!=2*n+1 || !recipe_plain_name(target.target))return {};
    // At the metric base (24) the prefix sums are exact. Each row must
    // reserve its last full quad, even when it is a separating blank.
    auto tokens=plain_tokens(target,24,true);
    if(!tokens || tokens->size()!=n)return {};
    const auto decode=[&](unsigned at){
        return at1_text::translated_glyph_scalar(std::uint16_t(target.target[at]*256u+target.target[at+1]));
    };
    flow::mark_dialogue_prose(*tokens,decode);
    std::array<unsigned,256> advances{};
    for(std::size_t i=0;i<n;++i)advances[i+1]=advances[i]+(*tokens)[i].advance;
    const auto units=[&](std::size_t lo,std::size_t hi) {return lo==hi?0u:24+advances[hi-1]-advances[lo];};
    // Both rows are available even if a short description would just fit
    // above the rule. Within a style prefer a clause boundary, then balance
    // visible line lengths rather than filling the two unequal rails equally.
    std::size_t split=0;
    unsigned best=0,imbalance=0;
    bool clause=false;
    for(std::size_t i=2;i<n;++i) {
        const auto &blank=(*tokens)[i-1],&left=(*tokens)[i-2],&right=(*tokens)[i];
        if(!blank.space || blank.join_space || left.space || right.space || left.link ||
           blank.prose_break==flow::ProseBreak::discouraged || left.glue_right || right.glue_left ||
           (left.decimal && right.decimal))continue;
        const auto a=units(0,i),b=units(i,n);
        const auto fit=composed_cell(std::min({cell,upper*24/a,lower*24/b}));
        const bool boundary=blank.prose_break==flow::ProseBreak::sentence ||
            blank.prose_break==flow::ProseBreak::clause || decode(left.offset)==U',';
        const auto difference=std::max(a,b)-std::min(a,b);
        if(fit>best || (fit==best && (boundary!=clause?boundary:difference<imbalance))) {
            split=i;best=fit;clause=boundary;imbalance=difference;
        }
    }
    // An indivisible phrase can still use the wider second row. Never split
    // a word or truncate an unusually wide translation just to keep the size.
    if(!split) {
        const auto normal=composed_cell(cell);
        if(units(0,n)*normal<=upper*24)return {{target.target,Bytes{0}},normal};
        best=composed_cell(std::min(cell,lower*24/units(0,n)));
    }
    if(!best)return {};
    Bytes left(target.target.begin(),target.target.begin()+2*split);left.push_back(0);
    Bytes right(target.target.begin()+2*split,target.target.end());
    return {{std::move(left),std::move(right)},best};
}

bool begin_song_description(const Cpu &c,std::uint32_t o) {
    constexpr unsigned list=0x41be30,first=list+6*48,second=first+48;
    const auto sp=c.r[29].w[0],widget=c.r[21].w[0];
    if(state.mode!=at1_text::Mode::present || !state.proportional || (widget!=first && widget!=second) ||
       c.r[31].w[0]!=0x117640 || o!=sp+464 || !span(sp,2272) ||
       ld64(sp+2216)!=0x1163f4 || ld64(sp+2256)!=0x31d164 ||
       ld32(0x31ce44)!=0x0c061f91 || ld32(0x31ce60)!=0xa1cf0000 ||
       ld32(0x31d15c)!=0x0c0458ec || ld32(list)!=0x411020 || ld32(list+16)!=306 ||
       ld32(first)!=0xc265b0 || ld32(second)!=0xc265b0 ||
       ld16(first+12)!=15 || ld16(second+12)!=15 || ld16(first+4)!=12 || ld16(second+4)!=12 ||
       ld16(first+6)!=55 || ld16(second+6)!=79 || ld8(o+4)!=16 || ld16(o+20) || ld16(o+26) ||
       ld16(o+22)!=288 || ld16(o+24)!=288 || ld8(o+30)!=100 || ld8(o+31)!=255 ||
       ld16(o+48) || ld16(o+174)!=100 || ld16(o+176)!=100)return false;
    const auto owner64=ld64(sp+2176);
    if(owner64>=kRamSize || !span(unsigned(owner64),2256))return false;
    const auto owner=unsigned(owner64),selection=ld32(owner+2188);
    if(!span(selection,6))return false;
    const auto song=db::songs.find(live_database(),ld16(selection+4));
    if(!song)return false;
    const auto src=song->description();const auto row=find_source(src);
    if(row==state.targets.size())return false;
    const auto &target=state.targets[row];
    if(target.external || target.format || !target.controls.empty() || !recipe_plain_name(target.original) ||
       target.original.size()>80)return false;
    const auto left=owner+2198,right=owner+2219;
    const auto split=std::min<std::size_t>(20,target.original.size()-1);
    if(ld32(first+24)!=left || ld32(second+24)!=right || ld32(o)!=(widget==first?left:right) ||
       !equal(left,std::span(target.original).first(split)) || ld8(left+split)!=0 ||
       !equal(right,std::span(target.original).subspan(split)))return false;
    // The price plate overlaps the upper row only (y=39..71). Keep a
    // four-pixel gap there and both 12 px panel insets on the lower row.
    constexpr unsigned price=second+48;
    if(ld16(price+12)!=5 || ld16(price+4)!=206 || ld16(price+6)!=39 ||
       ld32(price+16)!=87 || ld32(price+20)!=33)return false;
    const unsigned upper=ld16(price+4)-ld16(first+4)-4,lower=ld32(list+16)-2*ld16(second+4);
    auto plan=song_description_rows(target,ld16(o+22),upper*16,lower*16);
    if(!plan.cell)return false;
    return draw_composed_heading(c,o,ld32(o),row,std::move(plan.rows[widget==second]),0,{},plan.cell);
}

bool begin_reward_heading(const Cpu &c,std::uint32_t o) {
    constexpr unsigned widget=0x4a4788,suffix_base=db::retail::relocation+db::retail::enemy_suffix_pool.start;
    constexpr unsigned result_count=432,row_base=96,row_size=96,name_offset=12,name_capacity=23;
    const auto sp=c.r[29].w[0];
    if(state.mode!=at1_text::Mode::present || !state.proportional ||
       c.r[31].w[0]!=0x117640 || c.r[21].w[0]!=widget ||
       o!=sp+464 || !span(sp,2272) || ld64(sp+2216)!=0x1163f4 ||
       ld64(sp+2256)!=0x323e8c || ld16(widget+12)!=15)return false;

    // The producer at 323b68 formats the name and optional A–D suffix into
    // a result row. The Type 15 widget carries that copy, losing its ELF key.
    const auto owner=ld64(sp+2248), index=ld64(sp+2192);
    if(owner>=kRamSize || !span(std::uint32_t(owner),result_count+2) || index>=4 ||
       index>=ld16(owner+result_count))return false;
    const auto result=std::uint32_t(owner)+row_base+row_size*unsigned(index);
    const auto source=result+name_offset;
    if(result+row_size>kRamSize || ld32(widget+24)!=source || ld32(o)!=source)return false;
    const auto database=live_database();
    const auto enemy=db::enemies.find(database,ld16(result+8));
    // The retail producer sign-extends the variant at 323b48 and loads
    // table[variant+1] in the formatter's delay slot at 323b6c. A single
    // enemy stores -1; variants 0 through 3 are the letters A through D.
    const auto suffix_index=unsigned(std::int16_t(ld16(result+10))+1);
    const auto variant=db::enemy_suffixes.find(database,suffix_index);
    if(!enemy || !variant)return false;
    const auto suffix=variant->text();
    if(suffix!=suffix_base+8*suffix_index)return false;
    const auto suffix_size=suffix_index?2u:0u;
    if((suffix_index && (ld8(suffix)!=0x82 || ld8(suffix+1)!=0x5f+suffix_index)) || ld8(suffix+suffix_size))return false;

    const auto row=find_source(enemy->name());
    if(row==state.targets.size())return false;
    const auto &name=state.targets[row];
    const auto *suffix_bytes=ram_access_range(suffix,suffix_size+1);
    if(name.external || name.format || !name.controls.empty() || !recipe_plain_name(name.target) ||
       name.original.size()+suffix_size>name_capacity ||
       !equal(source,std::span(name.original).first(name.original.size()-1)) ||
       !equal(source+name.original.size()-1,{suffix_bytes,suffix_size+1}))return false;

    // The adjacent Type 25 header plate is 206 pixels wide. Leave the same
    // inset on both sides while preserving the original row centre.
    constexpr unsigned plate=widget-48;
    const auto inset=int(ld16(widget+4))-int(ld16(plate+4));
    if(ld16(plate+12)!=25 || ld32(plate+16)!=206 || inset!=2 ||
       (ld8(o+4)&15) || ld16(o+26) || ld16(o+48) || ld16(o+174)!=100 || ld16(o+176)!=100)return false;
    auto heading=name.target;
    heading.pop_back();
    heading.insert(heading.end(),suffix_bytes,suffix_bytes+suffix_size+1);
    return draw_composed_heading(c,o,source,row,std::move(heading),(206-2*inset)*16);
}

} // namespace ps2::at1_ui_text::detail
