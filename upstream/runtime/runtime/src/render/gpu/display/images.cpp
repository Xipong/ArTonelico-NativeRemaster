#include "state.hpp"
#include "../native_image_views.hpp"

namespace ps2::renderer::gpu::detail {

owned_image::Registry g_native_images;

void materialize_band_image();

bool is_band_image(const scene_source::ImageSource &key) {
    return key==scene_source::ImageSource{::at1::backdrop::descriptor,0,0};
}

owned_image::TextureViews g_texture_views(g_native_images);
unsigned int g_image_publications{};

void prune_expired_image_views() { g_texture_views.prune(); }

void reset_native_images() {
    g_texture_views.clear();g_native_images.clear();
    g_image_publications=0;g_band_image={};
    at1_tim2_transfer::reset_publications();
}

void materialize_band_image() {
    using namespace ::at1::backdrop;
    const auto &band=g_band_image;
    const auto bytes=band.band.tiles->read(); // already populated by the guest's ordered capture
    if(bytes.size()!=rgb_bytes || band.band.top+band_height>height || band.width<width+2*band.band.padding)
        throw std::logic_error("Invalid retained backdrop tile range");
    auto pixels=linear_image(bytes.data()+band.band.top*width*pixel_bytes,band_height,band.width,band.band.padding);
    publish_image({{descriptor,0,0},band.width,band_height,PSMCT24,pixels});
}

owned_image::PaletteSelection palette_selection(const scene_source::PaletteSource &source) {
    using Order=scene_source::PaletteSource::Order;
    const auto order=source.order==Order::linear ? owned_image::PaletteOrder::linear :
        source.order==Order::index4 ? owned_image::PaletteOrder::csm1_4 :
        source.order==Order::index8 ? owned_image::PaletteOrder::csm1_8 : static_cast<owned_image::PaletteOrder>(~0u);
    const auto &image=source.image;
    return {{image.object,image.part,image.bank},source.first,source.count,source.column,source.row,order};
}

std::shared_ptr<const owned_image::Palette> native_palette_view(
        const std::shared_ptr<const owned_image::Image> &image,const scene_source::PaletteSource &source) {
    return g_texture_views.palette(image,palette_selection(source));
}

owned_image::TextureLease bind_native_image(const std::uint32_t *s,const std::uint32_t *mip,scene_source::ImageSource source,
                                           const scene_source::PaletteSource &palette_source,
                                           std::span<const scene_source::ImageSource> mip_sources) {
    if(!(s[0]&2u) || !source)return {};
    const auto refuse=[]() -> owned_image::TextureLease {
        throw std::logic_error("source image has no complete native texture view");
    };
    const auto [width,height]=owned_image::source_texture_extent(s);
    const auto psm=s[14];
    const bool four=psm==PSMT4 || psm==PSMT4HL || psm==PSMT4HH;
    const bool indexed=four || psm==PSMT8 || psm==PSMT8H;
    owned_image::TextureSelection selection{{source.object,source.part,source.bank},
        indexed ? palette_selection(palette_source) : owned_image::PaletteSelection{}, {},
        width,height,psm,indexed ? s[16] : 0u,mip ? 1+mip_top_of(mip) : 1,s[20],bool(s[0]&32768u)};
    const auto extra_levels=selection.levels-1;
    if(extra_levels>selection.mips.size() || extra_levels>mip_sources.size())return refuse();
    for(unsigned i=0;i<extra_levels;++i) {
        const auto &image=mip_sources[i];
        selection.mips[i]={image.object,image.part,image.bank};
    }
    if(g_band_image.band.tiles && (is_band_image(source) || is_band_image(palette_source.image) ||
       std::ranges::any_of(mip_sources.first(extra_levels),is_band_image)))
        materialize_band_image();
    auto value=g_texture_views.resolve(selection);
    if(!value)return refuse();
    return value;
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void upload_surface_pixels(std::uint64_t resource,unsigned width,unsigned height,
                           std::shared_ptr<const std::vector<std::uint32_t>> pixels,bool surround,
                           ::at1::display_resources::RasterLease raster,::at1::display_resources::RasterGrid grid) {
    flush_all();
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_surface_rgb24(resource,width,height,std::move(pixels),surround,std::move(raster),grid);
}

void publish_image(const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> *owned_words) {
    owned_image::Publication cursor;
    while(!publish_image_step(source,owned_words,cursor)) {}
}

bool publish_image_step(const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> *owned_words,
                        owned_image::Publication &cursor,std::vector<std::uint8_t> *owned_bytes) {
    if(!cursor) {
        if(!source.valid() || !initialized || source.width>2048 || source.height>2048)
            throw std::runtime_error("Invalid native image publication");
        cursor=g_native_images.begin_upload({source.source.object,source.source.part,source.source.bank},
            {source.width,source.height,source.format},source.pixels,[] {},owned_words,owned_bytes);
    }
    if(!cursor.advance())return false;
    if(!cursor.result())throw std::runtime_error("Cannot publish native image resource");
    if(source.source==at1_tim2_transfer::SourceIdentity{::at1::backdrop::descriptor,0,0})g_band_image={};
    if(++g_image_publications==64) {
        prune_expired_image_views();
        g_image_publications=0;
    }
    return true;
}

void retire_images(std::span<const std::uint64_t> objects) {
    // Open batches and retained frames keep their leases after retirement
    // removes the revision from future lookups.
    bool changed=false;
    for (auto object:objects) {
        if(!object || object==::at1::backdrop::descriptor)g_band_image={};
        if (object) changed|=g_native_images.release_object(object);
        else changed|=g_native_images.release_if([](const auto &key) {
            return !(key.object&at1_tim2_transfer::kNativeSourceBit);
        });
    }
    if (changed) prune_expired_image_views();
}

bool select_palette(const scene_source::PaletteSource &source) {
    if(!source)return false;
    const auto &key=source.image;
    if(g_band_image.band.tiles && is_band_image(key))materialize_band_image();
    const auto image=g_native_images.find({key.object,key.part,key.bank});
    if(!image)return false;
    return bool(native_palette_view(image,source));
}

void image_state(ps2::state::Stream &state,at1_tim2_transfer::Publications *receipts) {
    if(state.saving() && g_band_image.band.tiles)materialize_band_image();
    auto images=state.saving() ? g_native_images.snapshot() : std::vector<owned_image::SavedImage>{};
    // renderer::state transfers checkpoint ownership while the EE is stopped.
    // A resident image may already have been invalidated for later guest draws.
    at1_tim2_transfer::Publications restored;
    state.tag("images");
    state.vec(images,[&](auto &image) {
        state.pod(image.source);state.pod(image.layout);state.vec(image.pixels);
        const at1_tim2_transfer::SourceIdentity key{image.source.object,image.source.part,image.source.bank};
        const auto bits=owned_image::bits_per_sample(image.layout.format);
        if(!key || !key.valid() || !bits || !image.layout.width || !image.layout.height ||
           image.layout.width>2048 || image.layout.height>2048 ||
           (std::uint64_t(image.layout.width)*image.layout.height*bits+7)/8!=image.pixels.size())
            throw std::runtime_error("invalid native image snapshot");
        const at1_tim2_transfer::Upload value{key,image.layout.width,image.layout.height,image.layout.format,image.pixels};
        std::uint8_t ready{};
        if(state.saving() && receipts)ready=receipts->contains(key);
        state.pod(ready);
        if(ready>1)throw std::runtime_error("invalid native image receipt");
        if(state.loading() && receipts && ready)restored.remember(value);
    });
    if(state.loading()) {
        g_band_image={};g_native_images.restore(images);g_texture_views.clear();
        if(receipts)*receipts=std::move(restored);
    }
}

} // namespace ps2::renderer::gpu
