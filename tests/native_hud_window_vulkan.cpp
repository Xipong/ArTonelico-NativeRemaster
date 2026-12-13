// Exercise the production HUD admission, window compositor and shaders together.
// Surface acquisition is replaced by offscreen RGBA/BGRA attachments for readback.
#include "native_display_fixture.hpp"
#include "native_hud_sample.hpp"
#include "ui/battle_number_pixels.inc"
#include "ui/window_packet_oracle.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <thread>

// Save the callback the renderer registers on its real device.
static At1VkDeviceLostCallbackInfo lost_callback{};
extern "C" At1VkDevice __real_at1VkCreateDevice(At1VkInstance, const At1VkDeviceDescriptor *);
extern "C" At1VkDevice __wrap_at1VkCreateDevice(At1VkInstance instance, const At1VkDeviceDescriptor *descriptor) {
    lost_callback=descriptor->deviceLostCallbackInfo;
    return __real_at1VkCreateDevice(instance,descriptor);
}

static std::uint64_t measured_upload_bytes{};
extern "C" At1VkBool __real_at1VkUploadBuffer(At1VkDevice,At1VkBuffer,std::uint64_t,const void *,std::size_t);
extern "C" At1VkBool __wrap_at1VkUploadBuffer(At1VkDevice device,At1VkBuffer buffer,std::uint64_t offset,
                                             const void *data,std::size_t bytes) {
    measured_upload_bytes+=bytes;
    return __real_at1VkUploadBuffer(device,buffer,offset,data,bytes);
}

namespace {
using namespace ps2::renderer::gpu;
constexpr unsigned width=2560,height=1440;

template<auto Release,class Handle>
auto own(Handle handle) {
    return std::unique_ptr<std::remove_pointer_t<Handle>,decltype(Release)>(handle,Release);
}

void verify_suspended_present() {
    namespace timing=ps2::session_timing;
    const auto before=host_presentation::boundary.snapshot().presents;
    const auto source_samples=timing::session.snapshot(timing::Metric::source_to_present).samples;
    const auto image_samples=timing::session.snapshot(timing::Metric::image_to_present).samples;
    DisplayReceipt receipt{};
    receipt.visible=receipt.ack_source=ps2::native_pointer_source(1,42);
    timing::session.image_selected(42,1,1,42,0);
    receipt.timing=timing::session.ready(42,1);
    g_present_inflight=true;
    // Suspension already consumed the source token while WSI was blocked.
    g_inflight_present_source=0;
    acknowledge_present(receipt,true,{
        .status=At1VkStatus_Success,
        .returned=SurfaceWorker::Clock::now(),
        .retired=true,
    });
    fixture::check(host_presentation::boundary.snapshot().presents==before+1,
                   "late successful Present still counts at the WSI boundary");
    fixture::check(timing::session.snapshot(timing::Metric::source_to_present).samples==source_samples &&
                   timing::session.snapshot(timing::Metric::image_to_present).samples==image_samples,
                   "late WSI success must not resurrect a suspended source or image");
}

void reference(const char *directory,const at1::window_ui::Canvas &canvas) {
    std::ofstream out(std::string(directory)+"/reference.json");out<<std::setprecision(17);
    out<<"{\"logical\":["<<canvas.space.width<<','<<canvas.space.height<<"],\"draws\":[";
    bool first=true;
    for(const auto &image:canvas.images) {
        if(!first)out<<',';
        first=false;
        const auto b=image.bounds;
        const auto uv=image.source_uv.value_or(at1::ui_coordinates::RectD{0,0,double(image.width),double(image.height)});
        // The public Packet stores source-space geometry as float. Round our
        // independently authored coordinates before physical projection, just
        // as a client of that contract must; never decode the produced packet.
        out<<"{\"kind\":\"image\",\"bounds\":["<<float(b.left)<<','<<float(b.top)<<','<<float(b.right)<<','<<float(b.bottom)
            <<"],\"rgba\":"<<image.rgba<<",\"size\":["<<image.width<<','<<image.height
            <<"],\"nearest\":"<<(image.sampling==at1::window_ui::ImageSampling::nearest?"true":"false")
            <<",\"uv\":["<<float(uv.left)<<','<<float(uv.top)<<','<<float(uv.right)<<','<<float(uv.bottom)<<"],\"pixels\":[";
        for(unsigned i=0;i<image.pixels.size();++i){if(i)out<<',';out<<image.pixels[i];}
        out<<"]}";
    }
    out<<"]}\n";
    fixture::check(bool(out),"cannot write connected source oracle");
}

bool draw(const ps2::renderer::State &state,const std::array<ps2::renderer::Vertex,2> &vertices,
          const fixture::Pair &pair,const at1::hud_source::TextureSource &sample={},
          const ps2::screen_source::CaptionPaint *paint=nullptr) {
    at1::hud_source::Scope owner(&pair);
    return draw_original_hud(state,vertices.data(),vertices.size(),sample,paint);
}

bool caption(const ps2::renderer::State &state,const at1::native_ui::Canvas &canvas,const fixture::Pair &pair) {
    at1::hud_source::Scope owner(&pair);
    return draw_native_ui(ps2::renderer::gpu::canvas_target(state.ctx[0]),canvas,nullptr);
}

void stage_samples(const char *directory) {
    at1::hud_source::epoch=7;
    const at1::ui_coordinates::DisplayMetrics display{int(width),int(height),int(width),int(height),41};
    at1::window_ui::publish_display(display);
    // Independent source-space oracle: it never decodes the production
    // packet, so packing/order/offset regressions still fail pixel readback.
    at1::window_ui::Canvas expected;
    expected.space=at1::ui_coordinates::make_canvas(display);
    const auto expect=[&](double x0,double y0,double x1,double y1,unsigned w,unsigned h,
                          const fixture::Pixels &pixels,bool nearest) {
        at1::window_ui::ImageQuad q;
        q.bounds={expected.space.width-1440+x0*2.25,y0*1080/448,
                  expected.space.width-1440+x1*2.25,y1*1080/448};
        q.width=w;q.height=h;
        q.source_uv=at1::ui_coordinates::RectD{0,0,double(w),double(h)};
        q.sampling=nearest?at1::window_ui::ImageSampling::nearest:at1::window_ui::ImageSampling::area;
        for(unsigned i=0;i<w*h;++i) {
            const auto pixel=pixels[i];
            q.pixels.push_back((pixel&0xffffffu)|((((pixel>>24)*255u+64u)/128u)<<24));
        }
        expected.images.push_back(std::move(q));
    };
    const auto owner=[&](double x0,double y0,double x1,double y1) {
        auto p=fixture::pair(x0,y0,x1,y1,x0,x1);
        p.first.display=p.second.display=display;return p;
    };
    auto image=owner(582,385,614,424); // exact retail dialogue indicator bounds
    image.first.family=image.second.family=at1::hud_source::Family::dialogue_advance;
    fixture::Pixels texels(32*64);
    for(unsigned y=0;y<39;++y)for(unsigned x=0;x<32;++x)
        texels[y*32+x]=((x==0?0u:x==31?64u:128u)<<24)|(y<<16)|(x<<8)|(70+x+y);
    const auto image_id=ps2::at1_tim2_transfer::kNativeSourceBit|31u;
    fixture::check(bool(ps2::renderer::gpu::g_native_images.upload({image_id,0,0},{32,64,ps2::renderer::PSMCT32},
        {reinterpret_cast<const std::uint8_t *>(texels.data()),texels.size()*sizeof texels[0]})),
        "native dialogue indicator publication refused");
    auto state=fixture::state();state.ctx[0].tex0=fixture::tex0(ps2::renderer::PSMCT32,5,6);
    const at1::hud_source::TextureSource sample{state.ctx[0].tex0,{image_id,0,0},{}};
    fixture::check(draw(state,fixture::vertices(image,.5,.5,32.5,39.5),image,sample),
                   "real window stage rejected source-owned image without packed upload");
    expect(582,385,614,424,32,39,texels,true);
    const auto bar=owner(500.25,110.25,564.25,116.25);
    fixture::check(draw(fixture::state(false),fixture::vertices(bar,.5,.5,8.5,4.5,0x401234e7),bar),
                   "real window stage rejected source bar");
    expect(500.25,110.25,564.25,116.25,1,1,{0x401234e7},true);
    const auto label=owner(500,125,564,143);
    auto canvas=fixture::dense(label);canvas.x=500;canvas.y=125;canvas.width=64;canvas.height=18;
    canvas.rgba.resize(256*72);
    for(unsigned y=0;y<72;++y)for(unsigned x=0;x<256;++x) {
        const unsigned alpha=x<3 || x>251 || y<2 || y>69?0:((x+y)%3?128:64);
        canvas.rgba[y*256+x]=(alpha<<24)|((x%251)<<16)|((y*3)<<8)|0xb7;
    }
    fixture::check(caption(fixture::state(),canvas,label),"real window stage rejected dense translated caption");
    expect(500,125,564,143,256,72,canvas.rgba,false);
    // A source-selected caption uses the exact original indexed image and
    // CLUT, then shares its immutable high-density raster with the real HUD
    // material consumer. No catalog/global material publication participates.
    const auto translated=owner(500,160,516,168);
    const auto caption_id=ps2::at1_tim2_transfer::kNativeSourceBit|32u;
    fixture::Bytes indices(32*16/2);
    for(unsigned i=0;i<32*16;++i)indices[i/2]|=std::uint8_t((i%16)<<((i&1)*4));
    fixture::Pixels colors(16);
    for(unsigned i=0;i<16;++i)colors[i]=0x80000000u|(i*13u<<16)|(i*7u<<8)|i*11u;
    auto caption_state=fixture::state();caption_state.ctx[0].tex0=fixture::tex0(ps2::renderer::PSMT4,5,4);
    const auto original=std::make_shared<at1::resources::SourceAsset>();
    original->asset_id="at1:window-caption-source";
    fixture::Bytes tim2(64+indices.size()+colors.size()*4);
    const auto word=[&](unsigned at,std::uint64_t value,unsigned bytes) {
        for(unsigned i=0;i<bytes;++i)tim2[at+i]=std::uint8_t(value>>(i*8));
    };
    std::memcpy(tim2.data(),"TIM2",4);tim2[4]=4;word(6,1,2);
    word(16,tim2.size()-16,4);word(20,colors.size()*4,4);word(24,indices.size(),4);word(28,48,2);word(30,16,2);
    tim2[33]=1;tim2[34]=3;tim2[35]=4;word(36,32,2);word(38,16,2);word(40,caption_state.ctx[0].tex0,8);
    std::copy(indices.begin(),indices.end(),tim2.begin()+64);
    for(unsigned i=0;i<16;++i)word(64+indices.size()+i*4,colors[i],4);
    original->tim2=std::move(tim2);
    fixture::check(bool(g_native_images.upload({caption_id,0,0},{32,16,ps2::renderer::PSMT4},indices)),
                   "caption original indices rejected");
    fixture::check(bool(g_native_images.upload({caption_id,1,0},{16,1,ps2::renderer::PSMCT32},
        {reinterpret_cast<const std::uint8_t *>(colors.data()),colors.size()*4})),"caption original CLUT rejected");
    at1::native_ui::Canvas ink;ink.width=16;ink.height=8;ink.raster_scale=4;
    ink.rgba.resize(64*32);
    for(unsigned y=0;y<32;++y)for(unsigned x=0;x<64;++x)
        ink.rgba[y*64+x]=((x%7?64u:128u)<<24)|((x*3u)<<16)|((y*5u)<<8)|0x73u;
    const auto caption_pixels=ink.rgba;
    ink.retain_caption(at1::image::ArtProfile::painted2d);
    const ps2::screen_source::CaptionPaint paint{ink.caption,original,{0,0,16,8}};
    const at1::hud_source::TextureSource original_texture{caption_state.ctx[0].tex0,{caption_id,0,0},
        {{caption_id,1,0},0,16,0,0,ps2::scene_source::PaletteSource::Order::linear}};
    fixture::check(draw(caption_state,fixture::vertices(translated,.5,.5,16.5,8.5),translated,original_texture,&paint),
                   "explicit caption artwork was not accepted by its original material");
    expect(500,160,516,168,64,32,caption_pixels,true);
    const auto &accepted=g_hud_builder.pending();
    fixture::check(accepted.draws.size()==4,"connected layer lost source order");
    fixture::near(accepted.draws[0].left,accepted.space.width-1440+582*2.25,"original image stayed in GS buffer coordinates");
    fixture::near(accepted.draws[2].right,accepted.space.width-1440+564*2.25,"caption used old source affine");
    auto stale_bar=bar;
    ++stale_bar.first.display.revision;
    ++stale_bar.second.display.revision;
    fixture::check(!draw(fixture::state(false),fixture::vertices(stale_bar),stale_bar),"stale HUD suppressed the fallback draw");
    fixture::check(g_hud_builder.pending().draws.size()==4,"stale draw discarded accepted HUD");
    fixture::check(!at1::window_ui::presented(11,41,7,at1::window_ui::Layer::hud),"offscreen draw forged a present receipt");
    // A field HUD base can arrive after overlays. The public entry must
    // compose it below those overlays, rather than replace the staged layer.
    at1::window_ui::Canvas base;
    base.space=accepted.space;base.frame=accepted.frame;base.layer=accepted.layer;
    base.owner_epoch=accepted.owner_epoch-1;
    base.authored_hud_base=true;base.images={expected.images[1]};
    fixture::check(!draw_window_ui(base) && accepted.draws.size()==4,
                   "revoked HUD base changed the staged overlay");
    ++base.owner_epoch;
    fixture::check(draw_window_ui(base) && accepted.draws.size()==5 &&
                   accepted.authored_hud_base &&
                   window_packet_oracle::image(accepted,0).pixels==base.images.front().pixels,
                   "authored HUD base did not precede the accepted overlay");
    fixture::check(!draw_window_ui(base) && accepted.draws.size()==5,
                   "duplicate HUD base changed the staged layer");
    expected.images.insert(expected.images.begin(),base.images.front());
    reference(directory,expected);
}

struct Rendered { std::uint64_t frame; std::vector<std::uint8_t> pixels; };
Rendered render(std::uint64_t frame,int x,int y,int w,int h,bool &replaced,
                std::optional<WindowRect> clip={},at1::hud_source::FieldMarker marker={},
                std::optional<at1::vulkan_scene::VisualCamera> camera={}) {
    const auto width=g_surface_width, height=g_surface_height;
    const std::size_t row=std::size_t(width)*4;
    const auto pitch=(row+255)&~std::size_t(255);
    auto &pictures=g_window_pictures;
    if(frame==12 && !replaced) {
        auto next=g_hud_builder.pending();next.frame=12;next.owner_epoch=8;
        fixture::check(stage_window_packet(std::move(next)),"next composed HUD frame rejected");
        replaced=true;
    }
    pictures.seal(frame);
    const auto display=at1::window_ui::display();
    const WindowPicture window{display,pictures.shown(display),{},marker};
    auto td=AT1_VK_TEXTURE_DESCRIPTOR_INIT;
    td.format=g_surface_format;
    td.size={width,height,1};
    td.usage=At1VkTextureUsage_ColorAttachment|At1VkTextureUsage_CopySrc;
    auto target=own<at1VkTextureRelease>(at1VkDeviceCreateTexture(g_device,&td));
    fixture::check(bool(target),"offscreen target");
    auto view=own<at1VkTextureRelease>(at1VkTextureAddRef(target.get()));
    auto encoder=own<at1VkEncoderRelease>(at1VkBeginEncoding(g_device));
    fixture::check(view && encoder,"offscreen view or encoder");
    auto attachment=AT1_VK_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    attachment.view=view.get();
    attachment.loadOp=At1VkLoadOp_Clear;
    attachment.storeOp=At1VkStoreOp_Store;
    attachment.clearValue={0,0,0,0};
    auto rd=AT1_VK_RENDER_PASS_DESCRIPTOR_INIT;
    rd.colorAttachmentCount=1;
    rd.colorAttachments=&attachment;
    {
        const auto pass=at1VkEncoderBeginRenderPass(encoder.get(),&rd);
        fixture::check(bool(pass),"offscreen pass");
        const auto plan=plan_window_ui(window,{x,y,w,h},{width,height},camera);
        if (plan.count) {
            VisualSceneOutput::SampledImage slot;
            slot.width=slot.height=16;
            slot.paint_serial=1;
            const ps2::native_video::BlitParams params{16,16,unsigned(w),unsigned(h),0};
            const auto tag=visual::blit_tag(slot,params,plan);
            auto later=plan;
            ++later.receipts[0].frame;
            fixture::check(tag && visual::blit_tag(slot,params,later)==tag,"new ticket preserves identical visible UI");
            ++later.draws[0].first_instance;
            fixture::check(visual::blit_tag(slot,params,later)!=tag,"changed HUD placement invalidates window pixels");
            WindowPlan empty;
            empty.drawable=plan.drawable;
            empty.content=1;
            const auto base=visual::blit_tag(slot,params,empty);
            slot.base_paint_serial=slot.paint_serial++;
            slot.changed_pixels=std::array<unsigned,4>{8,7,5,4};
            const WindowRect fitted{x,y,w,h};
            const ps2::native_video::PixelRect delta{unsigned(x+8),unsigned(y+7),5,4};
            const auto region=ps2::native_video::RepaintRegion::clipped(delta);
            const auto damage=[&](std::uint64_t previous,std::uint64_t next) {
                return visual::changed_window_layers(previous,next,fitted,slot.base_paint_serial,region);
            };
            fixture::check(damage(base,visual::blit_tag(slot,params,empty))==delta,
                "bounded scene damage restores the matching background");
            fixture::check(damage(tag,visual::blit_tag(slot,params,plan))==delta,
                "an unchanged HUD can be replayed only inside the scene damage");
            fixture::check(!visual::changed_window_layers(tag,visual::blit_tag(slot,params,plan),fitted,
                slot.paint_serial,region),"a different visual base requires a full repaint");
        }
        plan.record(encoder.get(),pass,{x,y,w,h},clip);
        const auto receipts=plan.receipts;
        at1VkRenderPassEnd(pass);
        const auto &hud=receipts[unsigned(at1::window_ui::Layer::hud)];
        fixture::check(!at1::window_ui::presented(11,41,7,at1::window_ui::Layer::hud),"encode forged a surface receipt");
        if(hud.frame)fixture::check(hud.frame==frame && hud.revision==41 && hud.owner_epoch==(frame==12?8u:7u) &&
                                  hud.layer==at1::window_ui::Layer::hud,"encoded layer ticket lost source owner");
        frame=hud.frame;
    }
    auto bd=AT1_VK_BUFFER_DESCRIPTOR_INIT;
    bd.size=pitch*height;
    bd.usage=At1VkBufferUsage_CopyDst;bd.memory=At1VkMemory_Readback;
    auto readback=own<at1VkBufferRelease>(at1VkDeviceCreateBuffer(g_device,&bd));
    fixture::check(bool(readback),"offscreen readback buffer");
    auto src=AT1_VK_TEXEL_COPY_TEXTURE_INFO_INIT;
    src.texture=target.get();
    auto dst=AT1_VK_TEXEL_COPY_BUFFER_INFO_INIT;
    dst.buffer=readback.get();
    dst.layout.bytesPerRow=pitch;
    dst.layout.rowsPerImage=height;
    at1VkEncoderCopyTextureToBuffer(encoder.get(),&src,&dst,&td.size);
    auto commands=own<at1VkCommandBufferRelease>(at1VkEncoderFinish(encoder.get()));
    fixture::check(bool(commands),"finish HUD frame");
    auto recorded=commands.get();
    const auto fence=at1VkSubmit(g_device,1,&recorded);
    fixture::check(fence!=0,"submit HUD frame");
    g_window_payload_pool.submitted(fence);
    at1VkDevicePoll(g_device,true,&fence);
    fixture::check(at1VkBufferInvalidate(readback.get(),0,bd.size),"invalidate HUD pixels");
    const auto *data=static_cast<const std::uint8_t *>(at1VkBufferHostPointer(readback.get()));
    fixture::check(data,"read mapped HUD pixels");
    std::vector<std::uint8_t> pixels(row*height);
    for(unsigned y=0;y<height;++y)std::memcpy(pixels.data()+y*row,data+y*pitch,row);
    if(g_surface_format==At1VkTextureFormat_BGRA8Unorm)
        for(std::size_t pixel=0;pixel<std::size_t(width)*height;++pixel)std::swap(pixels[4*pixel],pixels[4*pixel+2]);
    return {frame,std::move(pixels)};
}

void verify_field_marker() {
    g_window_pictures.reset();
    g_surface_width=800;g_surface_height=450;
    const at1::ui_coordinates::DisplayMetrics display{400,225,800,450,41};
    at1::window_ui::publish_display(display);
    // At (20,5,50), the perspective camera gives source (400,224).
    at1::vulkan_scene::VisualCamera camera{17,2,7,
        {400,0,0,0, 0,200,0,0, 2048,2048,1,1, 102400,101400,50,50},1.f};
    at1::hud_source::FieldMarker target{{20,5,50},17,2,41};
    bool replaced=true;
    const WindowRect fit{100,0,600,450};
    const auto raster=[&](WindowRect rect) {
        const auto frame=render(55,rect.x,rect.y,rect.width,rect.height,replaced,{},target,camera);
        fixture::check(!frame.frame,"a marker must not grant an interactive HUD receipt");
        return frame.pixels;
    };
    const auto check_center=[](const auto &pixels, unsigned x) {
        const auto center=4*(225*800+x);
        fixture::check(pixels[center]>240 && pixels[center+1]>175 && pixels[center+2]<135 && pixels[center+3]>245,
                       "destination lozenge missed the projected floor pick");
        const auto rim=center+4*8;
        fixture::check(pixels[rim+1]>190 && pixels[rim+2]>190,"destination ring missing");
    };
    const auto tag=[&] {
        const WindowPicture picture{display,{},{},target};
        const auto plan=plan_window_ui(picture,fit,{800,450},camera);
        VisualSceneOutput::SampledImage slot;slot.paint_serial=41;
        return visual::blit_tag(slot,{600,450,600,450,0},plan);
    };
    const auto first=tag();
    check_center(raster(fit),475);
    camera.world_to_screen[12]-=8000; // same source picture, different visual sample
    const auto second=tag();
    const auto damage=visual::changed_window_layers(first,second,fit);
    fixture::check(first && second!=first && damage && damage->x<=388 && damage->x+damage->width>=487,
                   "partial repaint must restore the previous marker and cover the new one");
    check_center(raster(fit),400);
    camera.world_to_screen[12]+=8000;
    camera.x_scale=.75f;
    check_center(raster({0,0,800,450}),475);
    camera.x_scale=1.f;
    camera.world_to_screen[12]-=40000; // exact left edge, ring must stop at the pillarbox
    const auto edge=raster(fit);
    check_center(edge,100);
    fixture::check(!edge[4*(225*800+92)+3],"destination painted over the black bars");
    const auto absent=[&] {
        const auto pixels=raster(fit);
        fixture::check(std::ranges::all_of(pixels,[](auto x){return x==0;}),"stale or invisible marker");
    };
    ++target.viewport;absent();--target.viewport;
    ++camera.generation;absent();--camera.generation;
    ++camera.identity;absent();--camera.identity;
    camera.world_to_screen[15]=-100;absent();
    camera.world_to_screen[15]=50;target={};absent();
}

void verify_changed_quads() {
    using namespace at1::window_ui;
    g_window_pictures.reset();
    g_surface_width=320;g_surface_height=180;
    const at1::ui_coordinates::DisplayMetrics display{320,180,320,180,41};
    publish_display(display);
    const WindowRect fit{40,0,240,180};
    Canvas canvas;
    canvas.frame=30;canvas.owner_epoch=7;canvas.layer=Layer::hud;canvas.space=space();
    // The left sprite can move underneath its translucent neighbour. The
    // remote third sprite must survive repeated updates on the acquired image.
    canvas.images={{{600,120,660,180},1,1,{0xff0000ffu}},
                   {{642,120,720,180},1,1,{0x8000ff00u}},
                   {{1200,780,1260,840},1,1,{0xffcc8844u}}};
    const auto stage=[&] {
        fixture::check(draw_window_ui(canvas),"stage changing HUD");
        g_window_pictures.seal(canvas.frame);
        WindowPicture picture{display,g_window_pictures.shown(display),{}};
        const auto plan=plan_window_ui(picture,fit,{320,180});
        const ps2::native_video::BlitParams params{240,180,240,180,0};
        VisualSceneOutput::SampledImage slot;slot.paint_serial=9;
        return visual::blit_tag(slot,params,plan);
    };
    bool replaced=true;
    const auto raster=[&](std::optional<WindowRect> clip={}) {
        return render(canvas.frame,fit.x,fit.y,fit.width,fit.height,replaced,clip).pixels;
    };
    auto prior_tag=stage();
    auto prior=raster();
    const auto check=[&](unsigned max_width,unsigned max_height) {
        ++canvas.frame;
        const auto next_tag=stage();
        const auto damage=visual::changed_window_layers(prior_tag,next_tag,fit);
        fixture::check(damage && damage->width<=max_width && damage->height<=max_height,
                       "HUD update exceeded the changed sprites");
        const auto [x,y,w,h]=*damage;
        auto full=raster();
        const auto clipped=raster(WindowRect{int(x),int(y),int(w),int(h)});
        fixture::check(full!=prior,"HUD mutation must change real pixels");
        for (unsigned row=0;row<g_surface_height;++row) for (unsigned col=0;col<g_surface_width;++col) {
            const auto &source=(col>=x && col<x+w && row>=y && row<y+h) ? clipped : prior;
            const auto offset=4*(row*g_surface_width+col);
            fixture::check(std::memcmp(&source[offset],&full[offset],4)==0,
                           "scissored HUD update differs from a full repaint");
        }
        prior=std::move(full);prior_tag=next_tag;
    };
    canvas.images[0].bounds={642,120,702,180};
    canvas.images[0].width=2;canvas.images[0].pixels={0xff0000ffu,0xffaa2211u};
    canvas.images[2].pixels=Pixels{0xffcc8844u}; // identical independent allocation at a new offset
    check(20,13);
    canvas.images[0].pixels[1]=0xff1122ccu; // same draw record, different texels
    check(13,13);
    std::swap(canvas.images[0],canvas.images[1]); // transparent overlapping siblings change order
    check(16,13);
    canvas.images[1].hud_anchor=at1::ui_layout::Anchor::left;
    check(93,13); // restore both sides of the aperture
    canvas.images.pop_back(); // number of siblings changes
    check(200,125);
}

void verify_upload_demand() {
    using namespace at1::window_ui;
    g_window_pictures.reset();
    g_window_payload_pool.clear();
    const at1::ui_coordinates::DisplayMetrics display{64,64,64,64,41};
    publish_display(display);
    Canvas canvas;
    canvas.owner_epoch=7;canvas.layer=Layer::hud;canvas.space=space();
    canvas.images={{{0,0,canvas.space.width,canvas.space.height},1,1,{0xff112233u}}};
    const auto stage=[&](unsigned frame,std::uint32_t color) {
        canvas.frame=frame;canvas.images[0].pixels=Pixels{color};
        Packet packet;
        fixture::check(encode(canvas,packet) && stage_window_packet(std::move(packet)),"stage demand-owned HUD");
        g_window_pictures.seal(frame);
    };
    measured_upload_bytes=0;
    // Every source is published in order. Only the last one has a drawable
    // consumer; the earlier packets must not initialize superseded pixels.
    for(unsigned frame=1;frame<=32;++frame)stage(frame,0xff000000u|frame);
    const auto discarded_bytes=measured_upload_bytes;
    fixture::check(!discarded_bytes,"superseded HUD packets still upload pixels without a consumer");
    bool replaced=true;
    const auto pixels=[&](unsigned frame,std::uint32_t color) {
        const auto result=render(frame,0,0,64,64,replaced);
        fixture::check(result.frame==frame && result.pixels.size()==64*64*4,"HUD demand readback shape");
        for(std::size_t i=0;i<result.pixels.size();++i)
            fixture::check(result.pixels[i]==std::uint8_t(color>>((i%4)*8)),"HUD demand pixels changed");
    };
    pixels(32,0xff000020u);
    const auto first_bytes=measured_upload_bytes;
    fixture::check(first_bytes==4*sizeof(float)+sizeof(Draw)+sizeof(std::uint32_t),
                   "selected HUD should initialize only its final packet");
    stage(33,0xff000020u);
    pixels(33,0xff000020u);
    fixture::check(measured_upload_bytes==first_bytes,"identical HUD lost its completed initialization");
    // Recycled storage must forget the prior packet's initialization, while
    // byte-identical retained layers keep theirs across new source tickets.
    stage(34,0xffaabbccu);pixels(34,0xffaabbccu);
    stage(35,0xff443322u);pixels(35,0xff443322u);
    fixture::check(measured_upload_bytes==3*first_bytes,"pooled HUD reused stale initialization");
    stage(36,0xff9a7856u);
    const auto selected=g_window_pictures.shown(display)[0];
    {
        auto cancelled=own<at1VkEncoderRelease>(at1VkBeginDeferredEncoding(g_device));
        fixture::check(cancelled && at1VkEncoderSealPendingUploads(cancelled.get()),"cancelled HUD encoder");
        selected->use(cancelled.get());
    }
    const auto prepared_bytes=measured_upload_bytes;
    fixture::check(prepared_bytes==4*first_bytes && selected->gpu->initialization.pending(),
                   "cancelled recorder lost the unsubmitted HUD initialization");
    const auto unrelated=at1VkSubmit(g_device,0,nullptr);
    fixture::check(unrelated && at1VkDevicePoll(g_device,true,&unrelated) && selected->gpu->initialization.pending(),
                   "unrelated submission consumed cancelled HUD initialization");
    pixels(36,0xff9a7856u);
    fixture::check(measured_upload_bytes==prepared_bytes && !selected->gpu->initialization.pending(),
                   "retry uploaded the completed HUD packet again");
    // Save and restore through the same surface checkpoint as live F5/F8.
    // The display and HUD owner remain unchanged as the game clock rewinds.
    at1::hud_source::epoch=canvas.owner_epoch;
    canvas.authored_hud_base=true;
    canvas.frame=37;
    fixture::check(draw_window_ui(canvas),"stage pre-load field HUD");
    g_window_pictures.seal(canvas.frame);
    const PresentTicket ticket{canvas.frame,display.revision,canvas.owner_epoch,Layer::hud};
    commit_presented({ticket,{}},true);
    auto modal=canvas;
    modal.authored_hud_base=false;modal.layer=Layer::modal;modal.frame=38;
    fixture::check(draw_window_ui(modal),"stage later modal");
    ps2::state::Writer saved;
    surface_state(saved);
    canvas.frame=8;
    fixture::check(!draw_window_ui(canvas) && presented(37,display.revision,canvas.owner_epoch,Layer::hud),
                   "saving must retain the current HUD and reject earlier draws");
    for(unsigned attempt=0;attempt<2;++attempt) {
        ps2::state::Reader input(saved.out.data(),saved.out.size());
        surface_state(input);
        input.require_end();
        fixture::check(!presented(37,display.revision,canvas.owner_epoch,Layer::hud) &&
                       !g_window_pictures.shown(display)[0],"restore retained old HUD or click receipt");
        canvas.images[0].pixels=Pixels{0xff124578u+attempt};
        fixture::check(draw_window_ui(canvas) && !draw_window_ui(canvas),
                       "restored HUD must be admitted exactly once");
        pixels(8,0xff124578u+attempt);
        fixture::check(!draw_window_ui(canvas),"sealed source reopened");
        g_window_pictures.seal(modal.frame);
        fixture::check(!g_window_pictures.shown(display)[1],"pre-load modal leaked into restored timeline");
    }
    std::cout<<"PASS HUD upload demand: 32 ordered sources, discarded_upload_bytes="<<discarded_bytes
             <<", selected_packet_bytes="<<first_bytes
             <<", exact RGBA, unchanged tickets, pooled replacement and cancelled-recorder retry.\n";
}

struct OffscreenRenderer {
    ~OffscreenRenderer() {
        // The sentinel acknowledges window input only. All rendering uses real Vulkan handles.
        g_surface=nullptr;
        shutdown();
    }
};
}

int main(int argc,char **argv) {
    OffscreenRenderer renderer;
    try {
        fixture::check(argc==2,"usage: native_hud_window_vulkan OUTPUT_DIRECTORY");
        fixture::check(init(nullptr),"initialize native Vulkan renderer");
        const std::string_view mode=argv[1];
        if (mode=="--battle-numbers") {number_pixels::verify();return 0;}
        g_surface=reinterpret_cast<At1VkSurface>(1);
        if (mode=="--hud-upload-demand") {
            g_surface_width=g_surface_height=64;
            g_surface_format=At1VkTextureFormat_RGBA8Unorm;
            fixture::check(select_surface_programs(),"prepare demand HUD compositor");
            verify_upload_demand();return 0;
        }
        if (mode=="--loss-on-idle" || mode=="--loss-on-resize") {
            fixture::check(lost_callback.callback,"renderer omitted its device loss callback");
            std::thread driver([] {
                lost_callback.callback(g_device,{"fixture driver loss",AT1_VK_STRLEN},lost_callback.userdata1);
            });
            driver.join();
            if (mode=="--loss-on-idle") wait_idle();
            else ps2::resize_window(width,height);
            return 0;
        }

        verify_suspended_present();
        for (int i=0; i<6; ++i) note_acquire(At1VkSurfaceGetCurrentTextureStatus_Timeout,1000.0);
        fixture::check(!surface_recovery_pending(),"a busy drawable must retain its swapchain");
        note_acquire(At1VkSurfaceGetCurrentTextureStatus_Outdated,0.0);
        fixture::check(g_surface_recovery.exchange(SurfaceRecovery::none)==SurfaceRecovery::swapchain,
                       "an outdated drawable must request a new swapchain");
        note_acquire(At1VkSurfaceGetCurrentTextureStatus_Lost,0.0);
        fixture::check(g_surface_recovery.exchange(SurfaceRecovery::none)==SurfaceRecovery::surface,
                       "a lost native surface must request replacement");

        g_surface_width=width;g_surface_height=height;
        g_surface_format=At1VkTextureFormat_RGBA8Unorm;
        fixture::check(select_surface_programs(),"prepare window compositor");
        auto first_window=g_programs->window;
        auto window_layout=g_window_layout;
        auto info=AT1_VK_DEVICE_INFO_INIT;
        fixture::check(at1VkDeviceGetInfo(g_device,&info)==At1VkStatus_Success,"read GPU adapter");
        const std::filesystem::path directory=argv[1];
        std::ofstream(directory/"adapter.txt").write(info.device.data,info.device.length);
        stage_samples(argv[1]);
        std::ofstream tickets(directory/"tickets.txt");
        unsigned frame,index=0;int x,y,w,h;bool bgra,replaced=false;
        while(std::cin>>frame>>x>>y>>w>>h>>bgra) {
            g_surface_format=bgra ? At1VkTextureFormat_BGRA8Unorm : At1VkTextureFormat_RGBA8Unorm;
            fixture::check(select_surface_programs() && g_window_layout==window_layout,"retain window bindings across formats");
            fixture::check(bgra || g_programs->window==first_window,"reuse returning window format");
            const auto result=render(frame,x,y,w,h,replaced);
            std::ofstream out(directory/(std::to_string(index++)+".rgba"),std::ios::binary);
            out.write(reinterpret_cast<const char *>(result.pixels.data()),result.pixels.size());
            fixture::check(bool(out),"write HUD frame");
            tickets<<result.frame<<'\n';
        }
        fixture::check(tickets.good() && std::cin.eof(),"invalid HUD frame requests or tickets");
        verify_changed_quads();
        verify_field_marker();
        return 0;
    } catch(const std::exception &error) {std::cerr<<error.what()<<'\n';return 1;}
}
