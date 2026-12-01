// Immutable native image/palette resource views. The source owner supplies
// every identity; physical graphics addresses never participate in lookup.
void reset_native_images() {
    g_image_bindings.clear();g_native_images.clear();g_palette_views.clear();
    g_image_publications=0;
    at1_tim2_transfer::reset_publications();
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
    const auto dimension=[](unsigned power,unsigned mode,unsigned bounds) {
        auto value=1u<<std::min(power,11u);
        if(mode>=2)value=std::max(value,1+ (mode==3 ? (bounds&1023u)|((bounds>>16)&1023u) :
            std::max(bounds&1023u,(bounds>>16)&1023u)));
        return value;
    };
    owned_image::Texture texture;
    texture.width=dimension(s[15]&255u,(s[7]>>24)&3u,s[18]);
    texture.height=dimension(s[15]>>8,(s[7]>>26)&3u,s[19]);
    texture.levels=mip ? 1+mip_top_of(mip) : 1;
    texture.texa=s[20];texture.aem=s[0]&32768u;
    const auto psm=s[14];
    const bool four=psm==PSMT4 || psm==PSMT4HL || psm==PSMT4HH;
    const bool indexed=four || psm==PSMT8 || psm==PSMT8H;
    const auto colors=four ? 16u : 256u;
    if(indexed) {
        texture.palette_format=s[16];
        if(!palette_source || palette_source.count<colors)return refuse();
        const auto &key=palette_source.image;
        const auto image=g_native_images.find({key.object,key.part,key.bank});
        if(!image || image->format!=texture.palette_format)return refuse();
        texture.palette=native_palette_view(image,palette_source);
        if(!texture.palette)return refuse();
    }
    for(unsigned i=0;i<texture.levels;++i) {
        const auto w=std::max(1u,(texture.width+(1u<<i)-1)>>i),h=std::max(1u,(texture.height+(1u<<i)-1)>>i);
        const auto identity=!i ? source : i<=mip_sources.size() ? mip_sources[i-1] : scene_source::ImageSource{};
        if(!identity)return refuse();
        auto image=g_native_images.find({identity.object,identity.part,identity.bank});
        if(!image || image->format!=psm || image->width<w || image->height<h)return refuse();
        texture.images[i]=std::move(image);
    }
    const auto key=texture.key();
    if(auto it=g_image_bindings.find(key);it!=g_image_bindings.end())if(auto value=it->second.lock())return value;
    // The admitted lease certifies coverage of the exact cropped palette.
    if(indexed) {
        for(unsigned i=0;i<colors;++i)
            if(!texture.palette->valid[i])return refuse();
    }
    auto value=std::make_shared<const owned_image::Texture>(std::move(texture));
    g_image_bindings[key]=value;
    return value;
}
