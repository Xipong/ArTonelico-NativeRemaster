#include "labels.hpp"
#include "../../at1_dialogue_scene.hpp"
#include "../../at1_dialogue_review.hpp"
#include "../../at1_story_controls.hpp"
#include "../../at1_text_heap.hpp"
#include "ps2/memory.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ps2::at1_text {
bool owns_dialogue_layout(std::uint32_t slot,std::uint32_t pointer);
}

namespace ps2::at1_ui_text::detail {
void retire_copy(std::size_t index) {
    const auto generation=state.copies[index].generation;
    for(const auto &s:state.scopes)require(!generation || s.copy_generation!=generation,
        "reuse active UI copied-dialogue generation; terminate session");
    state.copies[index]={};
}
CopyBinding *find_copy(std::uint32_t o) {
    if(o<copy_base+64 || o>=copy_base+64+copy_count*copy_stride || (o-copy_base-64)%copy_stride)return nullptr;
    const auto index=(o-copy_base-64)/copy_stride;auto &b=state.copies[index];
    if(!b.generation)return nullptr;
    if(ld32(o)!=b.pointer || ld16(o-64)!=b.id || ld32(o-60)!=b.selector) {retire_copy(index);return nullptr;}
    require(equal_owned(b.layout_proof,b.pointer,b.layout),"published UI copied-dialogue layout drift; terminate session");return &b;
}
bool copy_frame(const Cpu &c) {
    const auto slot=c.r[17].w[0],sp=c.r[29].w[0];
    if(slot<copy_base || slot>=copy_base+copy_count*copy_stride || (slot-copy_base)%copy_stride ||
       c.r[16].w[0]!=slot+244 || !span(sp,112) || c.r[31].w[0]!=0x13f2e8 || ld16(slot)==0xffff ||
       ld32(0x13ed88)!=0x27bdff90 || ld32(0x13f2e0)!=0x0c0f5bd4 || ld32(0x13f2e8)!=0xae300040)return false;
    // 13ed88 saves its caller at SP+104 in its original 112-byte frame.
    // Only these four retail direct callers enter that owner; the original JAL
    // and its return identity are checked, not an arbitrary readable stack word.
    const auto caller=ld32(sp+104);
    return (caller==0x13f3d8 || caller==0x13f408 || caller==0x13f438 || caller==0x13f4ac) &&
           ld32(caller-8)==0x0c04fb62;
}
void copied_dialogue(Cpu &c) {
    const auto slot=c.r[17].w[0];
    if(slot<copy_base || slot>=copy_base+copy_count*copy_stride || (slot-copy_base)%copy_stride)return;
    // Core has retired its old derived slot before delegating here. Revoke our
    // generation BEFORE its helper can overwrite that owned derived layout.
    retire_copy((slot-copy_base)/copy_stride);
    const auto source=c.r[30].w[0];auto i=find_source(source);
    Bytes jp,ru;
    if(i==state.targets.size())i=take_pickup_copy(c,source,jp,ru);
    // Both item producers can return card labels with protected # runs.
    // Share only the layout grammar after consuming their independent proofs.
    if(i==state.targets.size())i=take_receipt_copy(c,source,jp,ru);
    const auto origin=i<state.targets.size() && !jp.empty()?at1_text::CopyOrigin::field_pickup:
        at1_text::save_console_wordmark_source(source)?at1_text::CopyOrigin::save_status:at1_text::CopyOrigin::elf_ui;
    if(i==state.targets.size())i=take_recipe_copy(c,source,jp,ru);
    if(i==state.targets.size())i=take_salon_price(c,source,jp,ru);
    if(i==state.targets.size())i=take_procurement_copy(c,source,jp,ru);
    if(i==state.targets.size())i=take_learned_skills(c,source,jp,ru);
    if(i==state.targets.size() || state.targets[i].external || (state.targets[i].format && jp.empty()))return;
    auto &t=state.targets[i];
    const auto &original=t.format?jp:t.original,&replacement=t.format?ru:t.target;
    if(!binding() || c.r[28].w[0]!=0xa7ea70 || !copy_frame(c) || original.size()>234 || !equal(slot+244,original)) {
        ++stats.refusals;return;
    }
    ++stats.matched;t.seen=true;
    if(state.mode!=at1_text::Mode::present)return;
    std::uint32_t pointer=0;std::string why;
    if(!at1_text::present_external_dialogue(c,source,original,replacement,pointer,why,origin)) {
        ++stats.refusals;
        if(!t.copy_refusal_logged) {
            std::fprintf(stderr,"[at1-ui] copied source=%08x refused: %s\n",source,why.c_str());t.copy_refusal_logged=true;
        }
        return;
    }
    require(pointer && c.r[16].w[0]==pointer && span(pointer,4096),"UI copied-dialogue publication contract drift; terminate session");
    Bytes layout;for(unsigned at=0;at<4096;++at){layout.push_back(ld8(pointer+at));if(!layout.back())break;}
    require(!layout.empty() && layout.back()==0,"UI copied-dialogue layout bound; terminate session");
    state.copies[(slot-copy_base)/copy_stride]={++state.copy_generation,pointer,ld16(slot),ld32(slot+4),i,std::move(layout)};
}
bool dialogue_owner(std::uint32_t frame,std::uint32_t text) {
    return text>=copy_base+64 && text<copy_base+copy_stride*copy_count &&
        (text-copy_base-64)%copy_stride==0 && span(frame,dialogue_frame+80) &&
        ld64(frame+2144)==dialogue_caller && ld64(frame+dialogue_frame+64)==dialogue_loop &&
        ld16(text-64)!=0xffff && !ld8(text-64+19);
}
char32_t dialogue_scalar(std::uint16_t pair,std::span<const MenuCodepoint> pairs) {
    if(auto ch=at1_text::translated_glyph_scalar(pair)) return ch;
    const auto row=std::lower_bound(pairs.begin(),pairs.end(),pair,
        [](const auto &v,std::uint16_t code){return v.pair<code;});
    return row!=pairs.end()&&row->pair==pair ? row->scalar : 0;
}
// An admitted prefix includes its terminator; zero means the stock path.
std::size_t dialogue_tokens(std::span<const std::uint8_t> bytes,std::span<const MenuCodepoint> pairs,bool translated, ui::LabelRaster raster,unsigned &mark) {
    unsigned glyphs=0;
    for(std::size_t i=0;i<bytes.size();) {
        if(!bytes[i]) return glyphs*journal_stride(mark)<=journal_bytes ? i+1 : 0;
        if(bytes.size()-i<2) return 0;
        if(bytes[i]>=0x80) {
            const auto pair=std::uint16_t(bytes[i]*256u+bytes[i+1]);
            // 1320dc advances the fullwidth space without invoking the glyph
            // writer. It needs no outline and consumes no journal entry.
            if(pair==0x8140) {
                i+=2;
                continue;
            }
            const auto owned=at1_text::translated_glyph_scalar(pair);
            // A selected Cyrillic face owns only injected glyph codes. Mixed
            // stock/owned runs use the existing tile writer, not a substitute
            // face for the original Japanese glyphs.
            if(translated && translated_dialogue_font && !owned) return 0;
            const auto ch=owned ? owned : dialogue_scalar(pair,pairs);
            if(!bytes[i+1] || (!translated&&owned) || !ch ||
               ++glyphs>max_dialogue_glyphs) return 0;
            // A retail codepoint does not prove that the selected bundled face
            // has an outline (Mplus lacks, for example, CP932 9CD4 / U+615F).
            // Admit the entire line before retiring any guest glyph. The EE
            // font cache retains immutable tiles and negative lookups, so this
            // token scan never rerasterizes an already encountered character.
            ui::LabelGlyph glyph;
            if(!raster(ch,glyph) || !glyph.tile) return 0;
            const auto &b=glyph.ink;
            if(b.x0<b.x1 && b.y0<b.y1 && (b.x0<0 || b.x1>96 || b.y0<0 || b.y1>96)) return 0;
            i+=2;continue;
        }
        const std::string_view tail(reinterpret_cast<const char *>(bytes.data()+i),bytes.size()-i);
        using at1_story_controls::Grammar;
        const auto grammar=translated && tail.starts_with("SP") ? Grammar::interface_text : Grammar::dialogue;
        const auto control=at1_story_controls::ink_control(tail,grammar);
        if(!control)return 0; // sprites, shake and legacy ASCII still need their own handlers
        if(control.kind==at1_story_controls::Kind::scale && control.parameter!=100)mark=scaled_dialogue_signature;
        i+=control.consumed;
    }
    return 0;
}
std::uint64_t immutable_dialogue_face(ui::LabelRaster raster) {
    if(raster==bundled_label_glyph && label_renderer.ready())return label_renderer.generation();
#ifdef _WIN32
    if(raster==selected_dialogue_glyph && dialogue_renderer.ready())return dialogue_renderer.generation();
#endif
    return 0;
}

unsigned admit_dialogue_tokens(unsigned slot,std::span<const std::uint8_t> bytes,
                           std::span<const MenuCodepoint> pairs,bool translated,ui::LabelRaster raster) {
    // Only a selected internal face drawing private codes is independent of
    // the caller's CP932 table. Keep stock/mixed text and mutable providers
    // on the original preflight. The caller still authenticates the live slot
    // and published layout before this proof, even after slot reuse or RAM
    // restore. Proofs cover content only, never a guest pointer or draw state.
    const auto font_generation=immutable_dialogue_face(raster);
    auto *proof=translated && translated_dialogue_font && font_generation
        ? &dialogue_cache.sources[(slot-copy_base)/copy_stride] : nullptr;
    if(proof && proof->raster==raster && proof->font_generation==font_generation && proof->size && proof->size<=bytes.size() &&
       std::memcmp(proof->bytes.data(),bytes.data(),proof->size)==0) return proof->mark;
    unsigned mark=dialogue_signature;
    const auto size=dialogue_tokens(bytes,pairs,translated,raster,mark);
    if(proof && size) {
        std::copy_n(bytes.begin(),size,proof->bytes.begin());
        proof->size=size;
        proof->mark=mark;
        proof->raster=raster;
        proof->font_generation=font_generation;
    }
    return size ? mark : 0;
}

namespace review=::at1::dialogue_review;

// Opt-in shadow of the ordinary glyph leaf, not another rasterizer. The
// native return hook can decline the Canvas path (e.g. a translated font
// without the outline backend); the retail leaf still supplies exact pens
// and row indices. Mixed scale/object transforms outside this observed path
// are intentionally not interpreted.
struct GuestReview {
    struct Glyph { std::uint16_t wire{},x{},y{},scale{}; std::uint8_t row{}; };
    std::array<Glyph,255> glyphs;
    std::uint64_t source{},epoch{};
    unsigned frame{},text{},count{};
    bool unsupported{};
};
thread_local GuestReview guest_review;

void review_guest_glyph(unsigned frame,unsigned text) {
    auto &capture=guest_review;
    if(!capture.source || capture.frame!=frame || capture.text!=text || capture.unsupported || !ld32(frame+12))return;
    const auto p=ld32(frame+36);
    const auto row=ld8(frame+28);
    const auto sx=ld16(frame+60),sy=ld16(frame+62);
    if(!span(p,2) || ld8(p)<0x80 || row>=20 || !sx || sx!=sy ||
       ld16(text+174)!=100 || ld16(text+176)!=100 || capture.count>=capture.glyphs.size()) {
        capture.unsupported=true;
        return;
    }
    auto y=ld32(frame+20);
    if(ld16(text+48))y+=ld16(text+130+row*2)-ld16(text+24)*sy/100;
    capture.glyphs[capture.count++]={std::uint16_t(unsigned(ld8(p))*256+ld8(p+1)),
        std::uint16_t(ld32(frame+16)),std::uint16_t(y),sx,row};
}

void review_guest_pens(unsigned frame,unsigned text,std::span<const MenuCodepoint> pairs) noexcept try {
    auto &capture=guest_review;
    if(!capture.source || capture.frame!=frame || capture.text!=text)return;
    const auto source=std::exchange(capture.source,0);
    if(source!=review::ee_source() || capture.epoch!=scene_source::visual_epoch || capture.unsupported || !capture.count)return;
    std::string glyphs, rows;
    for(unsigned i=0;i<capture.count;++i) {
        const auto &g=capture.glyphs[i];
        if(i){glyphs+=';';rows+=',';}
        glyphs+=std::to_string(unsigned(dialogue_scalar(g.wire,pairs)))+','+
            std::to_string(int(g.x)-coordinates::gs_origin_x*16)+','+std::to_string(int(g.y)-coordinates::gs_origin_y*16)+','+
            std::to_string(g.scale);
        rows+=std::to_string(g.row);
    }
    std::fprintf(stderr,"[at1-dialogue-review] kind=ink source=%llu epoch=%llu slot=%u route=guest_glyph canvas=- cell16=%u,%u glyphs=%s rows=%s\n",
        static_cast<unsigned long long>(source),static_cast<unsigned long long>(capture.epoch),text-64,
        unsigned(ld16(text+22)),unsigned(ld16(text+24)),glyphs.c_str(),rows.c_str());
} catch (const std::bad_alloc &) { /* A review cannot revoke an admitted draw. */ }

void review_ink(std::uint64_t source,unsigned slot,const DialogueInk::Key &key,const ui::Canvas &canvas) noexcept try {
    const auto bounds=review::rectangle({canvas.x,canvas.y,canvas.x+int(canvas.width),canvas.y+int(canvas.height)});
    std::string glyphs;
    for(const auto &g:key.used()) {
        if(!glyphs.empty())glyphs+=';';
        glyphs+=std::to_string(unsigned(g.scalar))+','+std::to_string(g.x16)+','+std::to_string(g.y16)+','+std::to_string(g.scale);
    }
    std::fprintf(stderr,"[at1-dialogue-review] kind=ink source=%llu epoch=%llu slot=%u route=native_canvas canvas=%s cell16=%u,%u glyphs=%s rows=-\n",
        static_cast<unsigned long long>(source),static_cast<unsigned long long>(scene_source::visual_epoch),slot,
        canvas.width ? bounds.data() : "-",unsigned(key.cell_x),unsigned(key.cell_y),glyphs.empty() ? "-" : glyphs.c_str());
} catch (const std::bad_alloc &) { /* A review cannot revoke an admitted draw. */ }

bool paint_dialogue(unsigned frame,unsigned text,unsigned stride,std::span<const MenuCodepoint> pairs,bool &native_canvas) {
    const auto submit=ui::submitter.load();
    const auto raster=dialogue_raster(text);
    if(!submit || !raster) return false;
    const unsigned count=ld32(frame+dialogue_count);
    const auto font_epoch=dialogue_ink_font_epoch;
    DialogueInk::Key key;
    key.raster=raster;key.font_generation=immutable_dialogue_face(raster);
    key.cell_x=ld16(text+22);
    key.cell_y=ld16(text+24);
    bool reusable=key.font_generation!=0;
    for(unsigned i=0;i<count;++i) {
        const auto entry=frame+64+i*stride;
        const auto rgba=std::uint32_t(ld16(entry))|(std::uint32_t(ld16(entry+2))<<16);
        if(!(rgba>>24))continue;
        reusable &= (rgba>>24)==128;
        key.glyphs[key.count++]={rgba,int(ld16(entry+4))-coordinates::gs_origin_x*16,
            int(ld16(entry+6))-coordinates::gs_origin_y*16,dialogue_scalar(ld16(entry+8),pairs),
            stride==12 ? ld16(entry+10) : 100u};
    }
    if(const auto saved=reusable ? dialogue_cache.ink : nullptr; saved && saved->key.matches(key)) {
        auto canvas=saved->canvas;
        canvas.visual_owner={ui::VisualProducer::dialogue,text-64,0};
        native_canvas=submit(std::move(canvas)); // ordered native draw, geometry shared
        if(native_canvas)if(const auto source=review::ee_source())review_ink(source,text-64,key,saved->canvas);
        return native_canvas;
    }

    std::vector<::at1::text_renderer::PlacedGlyph> ink;
    ink.reserve(key.count);
    for(const auto &entry:key.used()) {
        ui::LabelGlyph glyph;
        if(!raster(entry.scalar,glyph) || !glyph.tile)return false;
        ink.push_back({std::move(glyph),entry.x16,entry.y16,entry.rgba,entry.scale});
    }
    ui::Canvas canvas;
    if(!::at1::text_renderer::make_dialogue_ink(ink,key.cell_x,key.cell_y,
            {0,0,coordinates::width,coordinates::height},canvas,
            immutable_dialogue_face(raster)))return false;
    // Empty ink deliberately draws nothing and needs no output allocation.
    if(!canvas.width) {
        if(const auto source=review::ee_source())review_ink(source,text-64,key,canvas);
        return true;
    }
    canvas.visual_owner={ui::VisualProducer::dialogue,text-64,0};
    if(!submit(canvas))return false;
    native_canvas=true;
    if(const auto source=review::ee_source())review_ink(source,text-64,key,canvas);
    if(reusable && font_epoch==dialogue_ink_font_epoch) try {
        dialogue_cache.ink=std::make_shared<DialogueInk>(DialogueInk{std::move(key),std::move(canvas)});
    } catch(const std::bad_alloc &) { /* Cache allocation cannot revoke an accepted draw. */ }
    return true;
}

} // namespace ps2::at1_ui_text::detail

namespace ps2::at1_ui_text {
using namespace detail;


// Journal lives in the original 2048-byte text scratch span. It has the same
// lifetime as the AOT frame, including budget resumption, not the prior line.
bool begin_dialogue(Cpu &c,std::span<const MenuCodepoint> pairs) {
    const auto frame=c.r[29].w[0],text=c.r[16].w[0],ctx=c.r[17].w[0];
    if(!span(frame,dialogue_frame)) return false;
    st32(frame+dialogue_mark,0);
    if(review::range()) {
        auto &capture=guest_review;
        capture.source=0;
        if(const auto source=review::ee_source(); source && dialogue_owner(frame,text)) {
            capture.source=source;
            capture.epoch=scene_source::visual_epoch;
            capture.frame=frame;capture.text=text;capture.count=0;capture.unsupported=false;
        }
    }
    if(!dialogue_owner(frame,text) || c.r[28].w[0]!=0xa7ea70 || !ui::submitter.load() ||
       !span(ctx,104) || (ctx&15) || static_cast<std::int32_t>(ld32(ctx+100))<0 || ld8(text+4)!=16 ||
       !ld16(text+22) || ld16(text+22)>512 || !ld16(text+24) || ld16(text+24)>512 ||
       ld16(text+174)!=100 || ld16(text+176)!=100) return false;
    // The unmeasured CR path can publish row metrics into the text object.
    // Keep that uncommon writer stock instead of executing its mutations twice.
    if(!ld16(text+48) && ld8(0xa76fc0)) return false;
    const auto slot=text-64,ptr=ld32(text);
    const bool original=ptr==slot+244;
    if(!original && !at1_text::owns_dialogue_layout(slot,ptr)) return false;
    if((original || !translated_dialogue_font) && !label_font_ready()) return false;
    const auto raster=dialogue_raster(text);
    if(!raster) return false;
    const auto bound=original?234u:translated_dialogue_bound;
    if(!span(ptr,bound)) return false;
    unsigned mark;
    try {
        mark=admit_dialogue_tokens(slot,{ram_access_range(ptr,bound),bound},pairs,!original,raster);
        if(!mark || (mark==scaled_dialogue_signature && (ld16(text+22)<2 || ld16(text+24)<2)))return false;
    } catch(const std::bad_alloc &) {
        return false; // Original batch and continuation still own this line.
    }
    st32(frame+2096,0); // Original glyph batch stays empty, including colour flushes.
    st32(frame+dialogue_count,0);
    st32(frame+dialogue_mark,mark);
    return true;
}
bool dialogue_glyph(Cpu &c) {
    const auto frame=c.r[6].w[0],text=c.r[5].w[0];
    if(c.r[31].w[0]!=0x13214c || c.r[29].w[0]+32!=frame || !dialogue_owner(frame,text)) return false;
    const auto stride=journal_stride(ld32(frame+dialogue_mark));
    if(!stride) {
        if(guest_review.source)review_guest_glyph(frame,text);
        return false;
    }
    const auto p=ld32(frame+36),count=ld32(frame+dialogue_count);
    const auto line=ld8(frame+28);
    require(span(p,2) && ld8(p)>=0x80 && count<journal_bytes/stride && line<20,
            "admitted dialogue token stream drift");
    const auto next=frame+64+count*stride;
    // SC persists across CR until another SC or 1X. The original handler
    // has already updated both scales before each ordinary glyph arrives.
    const auto scale=stride==12 ? ld16(frame+60) : 100u;
    if(stride==12) {
        require(scale>=65 && scale<=250 && scale==ld16(frame+62),"dialogue local scale drift");
        st16(next+10,scale);
    }
    auto y=ld32(frame+20);
    if(ld16(text+48))y+=ld16(text+130+line*2)-ld16(text+24)*scale/100;
    st16(next,retail_rgb(ld32(frame))|(retail_rgb(ld32(frame+4))<<8));
    st16(next+2,retail_rgb(ld32(frame+8))|(std::min(128u,ld32(frame+12))<<8));
    st16(next+4,ld32(frame+16));st16(next+6,y);
    st16(next+8,std::uint16_t(ld8(p)*256u+ld8(p+1)));
    st32(frame+dialogue_count,count+1);
    c.pc=c.r[31].w[0];return true;
}
int finish_dialogue(Cpu &c,std::span<const MenuCodepoint> pairs) {
    const auto frame=c.r[29].w[0],text=c.r[16].w[0],ctx=c.r[17].w[0];
    if(!dialogue_owner(frame,text))return 0;
    const auto stride=journal_stride(ld32(frame+dialogue_mark));
    if(!stride) {
        if(guest_review.source)review_guest_pens(frame,text,pairs);
        return 0;
    }
    const auto count=ld32(frame+dialogue_count);
    require(count<=journal_bytes/stride && ld32(frame+2096)==0,"admitted dialogue journal drift");
    st32(frame+dialogue_mark,0);
    bool native_canvas=false;
    // The admitted journal has already retired the original glyph batch.
    // One writer owns it. Never replay a second writer after publication.
    require(!count || paint_dialogue(frame,text,stride,pairs,native_canvas),
            "admitted native dialogue ink refused; terminate session");
    ::at1::dialogue_scene::admit_body(text-64,frame+dialogue_frame,ctx,native_canvas);
    return 2;
}

} // namespace ps2::at1_ui_text
