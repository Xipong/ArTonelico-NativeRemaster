#include "state.hpp"
#include "../native_image_views.hpp"
#include "qmap_sheet.hpp"

namespace ps2::renderer::gpu::detail {

bool is_band_image(const scene_source::ImageSource &key) {
    return key==scene_source::ImageSource{::at1::backdrop::descriptor,0,0};
}

namespace {

// A texture view borrows its registry. Keep both lifetimes and all revision
// invalidation here; consumers may retain a revision, never mutate the store.
struct NativeImages {
    owned_image::Registry registry;
    owned_image::TextureViews views{registry};
    unsigned publications{};
    QmapSheets sheets;

    void reset() {
        sheets={};
        views.clear();
        registry.clear();
        publications=0;
        g_band_image={};
        at1_tim2_transfer::reset_publications();
    }

    void restore(std::span<const owned_image::SavedImage> images) {
        g_band_image={};
        registry.restore(images);
        sheets={};
        views.clear();
    }

    bool publish_step(const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> *owned_words,
                      owned_image::Publication &cursor,std::vector<std::uint8_t> *owned_bytes) {
        if(!cursor) {
            if(!source.valid() || !initialized || source.width>2048 || source.height>2048)
                throw std::runtime_error("Invalid native image publication");
            cursor=registry.begin_upload(source.source,
                {source.width,source.height,source.format},source.pixels,[] {},owned_words,owned_bytes);
        }
        if(!cursor.advance())return false;
        if(!cursor.result())throw std::runtime_error("Cannot publish native image resource");
        if(is_band_image(source.source))g_band_image={};
        if(++publications==64) {
            views.prune();
            publications=0;
        }
        return true;
    }

    void retire(std::span<const std::uint64_t> objects) {
        // Retirement affects new lookups, not open batches or retained frames.
        bool changed=false;
        for(auto object:objects) {
            if(!object || object==::at1::backdrop::descriptor)g_band_image={};
            if(object)changed|=registry.release_object(object);
            else changed|=registry.release_if([](const auto &key){return !key.native();});
        }
        if(changed){views.prune();sheets.prune();}
    }
};

NativeImages native_images;

void materialize_band_image() {
    using namespace ::at1::backdrop;
    const auto &band=g_band_image;
    const auto bytes=band.band.tiles->read(); // already populated by the guest's ordered capture
    if(bytes.size()!=rgb_bytes || band.band.top+band_height>height || band.width<width+2*band.band.padding)
        throw std::logic_error("Invalid retained backdrop tile range");
    const auto rows=band_rows(band.band.top,band.band.padding);
    auto pixels=linear_image(bytes.data()+rows.first*width*pixel_bytes,band.band.top,band.width,band.band.padding);
    publish_image({{descriptor,0,0},band.width,band_height,PSMCT24,pixels});
}

} // namespace

void bind_qmap_sheet(hw::SceneWorldDraw &draw) { native_images.sheets.bind(draw,native_images.registry); }

void reset_native_images() { native_images.reset(); }

std::shared_ptr<const owned_image::Image> find_native_image(scene_source::ImageSource key) {
    return native_images.registry.find(key);
}

std::shared_ptr<const owned_image::Palette> native_palette_view(
        const std::shared_ptr<const owned_image::Image> &image,const scene_source::PaletteSource &source) {
    return native_images.views.palette(image,source);
}

owned_image::TextureLease bind_native_image(const std::uint32_t *s,unsigned mip_top,scene_source::ImageSource source,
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
    owned_image::TextureSelection selection{source,
        indexed ? palette_source : scene_source::PaletteSource{}, {},
        width,height,psm,indexed ? s[16] : 0u,1+mip_top,s[20],bool(s[0]&32768u)};
    const auto extra_levels=selection.levels-1;
    if(extra_levels>selection.mips.size() || extra_levels>mip_sources.size())return refuse();
    std::copy_n(mip_sources.begin(),extra_levels,selection.mips.begin());
    if(g_band_image.band.tiles && (is_band_image(source) || is_band_image(palette_source.image) ||
       std::ranges::any_of(mip_sources.first(extra_levels),is_band_image)))
        materialize_band_image();
    auto value=native_images.views.resolve(selection);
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
    return native_images.publish_step(source,owned_words,cursor,owned_bytes);
}

void retire_images(std::span<const std::uint64_t> objects) {
    native_images.retire(objects);
}

bool select_palette(const scene_source::PaletteSource &source) {
    if(!source)return false;
    const auto &key=source.image;
    if(g_band_image.band.tiles && is_band_image(key))materialize_band_image();
    const auto image=find_native_image(key);
    if(!image)return false;
    return bool(native_palette_view(image,source));
}

void image_state(ps2::state::Stream &state,at1_tim2_transfer::Publications *receipts) {
    if(state.saving() && g_band_image.band.tiles)materialize_band_image();
    auto images=state.saving() ? native_images.registry.snapshot() : std::vector<owned_image::SavedImage>{};
    // renderer::state transfers checkpoint ownership while the EE is stopped.
    // A resident image may already have been invalidated for later guest draws.
    at1_tim2_transfer::Publications restored;
    state.tag("images");
    state.vec(images,[&](auto &image) {
        state.pod(image.source);state.pod(image.layout);state.vec(image.pixels);
        const auto &key=image.source;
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
        native_images.restore(images);
        if(receipts)*receipts=std::move(restored);
    }
}

} // namespace ps2::renderer::gpu
