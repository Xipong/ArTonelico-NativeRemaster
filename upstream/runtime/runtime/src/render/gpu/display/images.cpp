#include "state.hpp"

namespace ps2::renderer::gpu::detail {

owned_image::Registry g_native_images;

::at1::display_resources::BandImage g_band_image;

void materialize_band_image();

bool is_band_image(const scene_source::ImageSource &key) {
    return key==scene_source::ImageSource{::at1::backdrop::descriptor,0,0};
}

std::map<owned_image::Texture::Key, std::weak_ptr<const owned_image::Texture>> g_image_bindings;

using PaletteViewKey=std::array<std::uint64_t,7>;

struct PaletteView {
    std::weak_ptr<const owned_image::Image> source;
    std::shared_ptr<const owned_image::Palette> palette;
};

std::map<PaletteViewKey, PaletteView> g_palette_views;

unsigned int g_image_publications{};

// Immutable native image/palette resource views. The source owner supplies
// every identity; physical graphics addresses never participate in lookup.

struct TextureSelection {
    scene_source::ImageSource image;
    scene_source::PaletteSource palette;
    std::array<scene_source::ImageSource,6> mips{};
    std::uint32_t width,height,format,palette_format,levels,texa;
    bool aem;
    bool operator==(const TextureSelection &) const =default;
};

struct TextureSelections {
    struct Entry {
        std::uint64_t revision{};
        TextureSelection selection{};
        std::weak_ptr<const owned_image::Texture> lease;
    };
    std::array<Entry,128> entries{};

    Entry &at(const TextureSelection &selection) noexcept {
        const auto id=selection.image.object^(selection.palette.image.object<<1);
        const auto hash=(id^(id>>16)^(id>>32))*0x9e3779b97f4a7c15ull;
        const auto variant=selection.image.bank+17u*selection.palette.first+5u*selection.palette.image.bank;
        return entries[((hash>>32)^variant)&(entries.size()-1)];
    }

};

TextureSelections g_texture_selections;

void prune_expired_image_views() {
    std::erase_if(g_image_bindings,[](const auto &entry){return entry.second.expired();});
    std::erase_if(g_palette_views,[](const auto &entry){return entry.second.source.expired();});
}

void reset_native_images() {
    g_image_bindings.clear();g_native_images.clear();g_palette_views.clear();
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

PaletteViewKey palette_view_key(const owned_image::Image &image,const scene_source::PaletteSource &source) {
    return {image.id,image.revision,source.first,source.count,source.row,source.column,std::uint32_t(source.order)};
}

owned_image::PalettePatch palette_patch(const scene_source::PaletteSource &source) {
    if(source.first>=512u)return {};
    using Order=scene_source::PaletteSource::Order;
    const auto order=source.order==Order::linear ? owned_image::PaletteOrder::linear :
        source.order==Order::index4 ? owned_image::PaletteOrder::csm1_4 :
        source.order==Order::index8 ? owned_image::PaletteOrder::csm1_8 : static_cast<owned_image::PaletteOrder>(~0u);
    // Each native view owns just the selected colors. The original slot's
    // starting entry and wrap do not enter the texture's index space.
    return {0,source.count,source.column,source.row,order};
}

std::shared_ptr<const owned_image::Palette> native_palette_view(
        const std::shared_ptr<const owned_image::Image> &image,const scene_source::PaletteSource &source) {
    const auto identity=palette_view_key(*image,source);
    if(const auto found=g_palette_views.find(identity);found!=g_palette_views.end())
        return found->second.palette;
    auto palette=g_native_images.load_palette({},*image,palette_patch(source));
    if(palette)g_palette_views.emplace(identity,PaletteView{image,palette});
    return palette;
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
    const auto colors=four ? 16u : 256u;
    TextureSelection selection{source,indexed ? palette_source : scene_source::PaletteSource{}, {},
        width,height,
        psm,indexed ? s[16] : 0u,mip ? 1+mip_top_of(mip) : 1,s[20],bool(s[0]&32768u)};
    const auto extra_levels=selection.levels-1;
    if(extra_levels>selection.mips.size() || extra_levels>mip_sources.size())return refuse();
    std::copy_n(mip_sources.begin(),extra_levels,selection.mips.begin());
    if(g_band_image.band.tiles && (is_band_image(selection.image) || is_band_image(selection.palette.image) ||
       std::ranges::any_of(selection.mips,is_band_image)))
        materialize_band_image();
    auto &entry=g_texture_selections.at(selection);
    const auto revision=g_native_images.image_generation();
    if (entry.revision==revision && entry.selection==selection)
        if (auto lease=entry.lease.lock())return lease;

    owned_image::Texture texture;
    texture.width=selection.width;texture.height=selection.height;
    texture.levels=selection.levels;texture.texa=selection.texa;texture.aem=selection.aem;
    if(indexed) {
        texture.palette_format=selection.palette_format;
        if(!palette_source || palette_source.count<colors)return refuse();
        const auto &key=palette_source.image;
        const auto image=g_native_images.find({key.object,key.part,key.bank});
        if(!image || image->format!=texture.palette_format)return refuse();
        texture.palette=native_palette_view(image,palette_source);
        if(!texture.palette)return refuse();
    }
    for(unsigned i=0;i<texture.levels;++i) {
        const auto w=std::max(1u,(texture.width+(1u<<i)-1)>>i),h=std::max(1u,(texture.height+(1u<<i)-1)>>i);
        const auto identity=!i ? source : selection.mips[i-1];
        if(!identity)return refuse();
        auto image=g_native_images.find({identity.object,identity.part,identity.bank});
        if(!image || image->format!=psm || image->width<w || image->height<h)return refuse();
        texture.images[i]=std::move(image);
    }
    const auto key=texture.key();
    if(auto it=g_image_bindings.find(key);it!=g_image_bindings.end())if(auto value=it->second.lock()) {
        entry={revision,selection,value};
        return value;
    }
    // The admitted lease certifies coverage of the exact cropped palette.
    if(indexed) {
        for(unsigned i=0;i<colors;++i)
            if(!texture.palette->valid[i])return refuse();
    }
    auto value=std::make_shared<const owned_image::Texture>(std::move(texture));
    g_image_bindings[key]=value;
    entry={revision,selection,value};
    return value;
}

} // namespace ps2::renderer::gpu::detail

namespace ps2::renderer::gpu {

using namespace detail;

void upload_surface_rgb24(std::uint64_t resource,unsigned width,unsigned height,
                          std::span<const std::uint8_t> rgb,bool surround,
                          ::at1::display_resources::RasterLease raster) {
    if (!resource || !width || !height || width>2048 || height>2048 ||
        (raster ? !rgb.empty() : rgb.size()!=std::size_t(width)*height*3))
        throw std::invalid_argument("invalid native surface RGB image");
    if(raster) {
        upload_surface_pixels(resource,width,height,{},surround,std::move(raster));
        return;
    }
    auto pixels=std::make_shared<std::vector<std::uint32_t>>(std::size_t(width)*height);
    for(std::size_t i=0;i<pixels->size();++i)
        (*pixels)[i]=std::uint32_t(rgb[3*i])|(std::uint32_t(rgb[3*i+1])<<8)|(std::uint32_t(rgb[3*i+2])<<16);
    upload_surface_pixels(resource,width,height,std::move(pixels),surround,{});
}

void upload_surface_pixels(std::uint64_t resource,unsigned width,unsigned height,
                           std::shared_ptr<const std::vector<std::uint32_t>> pixels,bool surround,
                           ::at1::display_resources::RasterLease raster,::at1::display_resources::RasterGrid grid) {
    flush_all();
    hw::scene_position(static_cast<std::uint32_t>(g_commands.size()));
    hw::scene_surface_rgb24(resource,width,height,std::move(pixels),surround,std::move(raster),grid);
}

void publish_image(const at1_tim2_transfer::Upload &source) {publish_image(source,nullptr);}

void publish_image(const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> *owned_words) {
    owned_image::Publication cursor;
    while(!publish_image_step(source,owned_words,cursor)) {}
}

bool publish_image_step(const at1_tim2_transfer::Upload &source,std::vector<std::uint32_t> *owned_words,
                        owned_image::Publication &cursor,std::vector<std::uint8_t> *owned_bytes) {
    if(!cursor) {
        if(!source.valid() || !g_pc_scene || source.width>2048 || source.height>2048)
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
        g_band_image={};g_native_images.restore(images);g_image_bindings.clear();g_palette_views.clear();
        if(receipts)*receipts=std::move(restored);
    }
}

} // namespace ps2::renderer::gpu
