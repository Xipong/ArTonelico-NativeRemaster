// Source-transfer boundary. Materials leaving this file own immutable native
// images/palettes. Placement exists solely for consumers still using guest
// transfer addresses; it never enters the native texture cache key.

void materialize_images(const Range &range,bool revoke) {
    if(g_image_materializing || g_image_placements.empty())return;
    g_image_materializing=true;
    bool queued=false;
    for(auto &entry:g_image_placements) {
        if(!vram_overlaps(entry.range,range) || entry.packed)continue;
        PreOp op;
        const auto &image=*entry.image;
        const auto offset=arena_append(entry.payload.data(),entry.payload.size());
        const std::uint32_t rec[]{entry.bp,entry.bw,image.format,0,0,image.width,0,
            image.width*image.height,offset,0,owned_image::bits_per_sample(image.format)};
        std::copy_n(rec,11,op.rec);
        op.range=entry.range;op.x1=image.width-1;op.y1=image.height-1;
        op.image=++g_image_ids;op.rect_unaliased=true;
        // All earlier readers are already recorded by the caller. Reusing
        // queue_pre here would recursively flush the batch being prepared.
        g_pre.push_back(op);g_pre_has_upload=true;
        entry.packed=true;queued=true;
    }
    if(queued)emit_pre();
    if(revoke) {
        std::erase_if(g_image_placements,[&](const auto &entry){return vram_overlaps(entry.range,range);});
        std::erase_if(g_image_bindings,[](const auto &entry){return entry.second.expired();});
    }
    g_image_materializing=false;
}

void materialize_palette() {
    if(!g_image_palette_dirty || !g_image_palette)return;
    // This immutable value may include entries inherited from an unknown
    // GPU-produced palette. Copy only certified entries and retain the other
    // entries of the current slot, at this exact ordered command boundary.
    emit_pre();
    std::array<std::uint32_t,528> payload{};
    std::copy(g_image_palette->entries.begin(),g_image_palette->entries.end(),payload.begin());
    for(unsigned i=0;i<512;++i)if(g_image_palette->valid[i])payload[512+i/32]|=1u<<(i&31);
    const auto offset=arena_append(payload.data(),sizeof payload);
    const std::uint32_t rec[12]{g_clut_slot,g_clut_slot,offset,0x80000000u,0,0,0,0,0,0,512u<<16,0};
    const auto at=arena_append(rec,sizeof rec);
    g_commands.push_back({kLoadClut,1,1,push_params({at,1})});
    g_clut_use[g_clut_slot]=clut_keep;
    g_image_palette_dirty=false;
}

void reset_native_images() {
    g_image_placements.clear();g_image_bindings.clear();g_native_images.clear();
    g_palette_views.clear();g_palette_selection.reset();g_image_publications=0;
    g_image_palette.reset();g_image_palette_dirty=false;g_image_materializing=false;
}

bool record_native_image(const at1_tim2_transfer::SourceIdentity &source,unsigned width,unsigned height,
                         unsigned format,unsigned block,unsigned stride,std::span<const std::uint8_t> bytes,
                         bool required) {
    const auto bits=owned_image::bits_per_sample(format);
    const auto size=(std::uint64_t(width)*height*bits+7)/8;
    if(!g_pc_scene || !source.object || !source.valid() || !bits || !width || !height ||
       size>bytes.size() || width>2048 || height>2048)return false;
    unsigned pw,ph;page_size(format,pw,ph);
    if(width>std::max(1u,stride*64/pw)*pw)return false;
    const auto range=pages(block,stride,format,0,0,width-1,height-1);
    if(range.lo>=range.hi || range.hi>kMemorySize)return false;
    // A render target is a surface, not a TIM2 asset. Its partial-lane edits
    // remain with that owner until its author is migrated to SurfaceUpdate.
    emit_all();
    const bool isolated=hw::scene_scratch_write_isolated(range.lo,range.hi);
    if(!isolated && !required)return false;
    const owned_image::SourceKey key{source.object,source.part,source.bank};
    auto resource=g_native_images.upload(key,{width,height,format},bytes);
    if(!resource)return false;
    if(++g_image_publications==64) {
        std::erase_if(g_image_bindings,[](const auto &entry){return entry.second.expired();});
        std::erase_if(g_palette_views,[](const auto &entry){return entry.second.expired();});
        g_image_publications=0;
    }
    const auto old=std::find_if(g_image_placements.begin(),g_image_placements.end(),[&](const auto &e) {
        return e.bp==block && e.bw==stride && e.image==resource;
    });
    if(old==g_image_placements.end()) {
        // An identical destination/shape replaces all bits owned by the old
        // asset. No future address reader can observe that superseded value.
        std::erase_if(g_image_placements,[&](const auto &e) {
            return e.bp==block && e.bw==stride && e.image->format==format &&
                e.image->width==width && e.image->height==height;
        });
        // Preserve untouched lanes/holes for a later non-native reader before
        // replacing another asset's placement. Live materials keep its lease.
        materialize_images(range,true);
        constexpr std::size_t max_placements=1024;
        if(g_image_placements.size()>=max_placements)materialize_images({0,kMemorySize},true);
        g_image_placements.push_back({key,std::move(resource),block,stride,range,
            std::vector<std::uint8_t>(bytes.begin(),bytes.begin()+size),false});
        const std::uint32_t rec[]{block,stride,format,0,0,width,0,width*height,0,0,bits};
        stamp_upload(rec);
    }
    // Localization and battle source witnesses observe the original host
    // bytes, without making those bytes take a round-trip through the GPU.
    hd_bind_sources();
    if(hd_tracking()) {
        const std::uint32_t rec[]{block,stride,format,0,0,width,0,width*height,0,0,bits};
        g_hd.upload(rec,bytes.first(size));
        if(g_battle_probe.tracking())g_battle_probe.upload(rec,bytes.first(size));
    }
    if(!isolated)materialize_images(range,true);
    return true;
}

bool accept_native_image(const std::uint8_t *bytes,std::size_t count) {
    auto &im=g_image;
    if(!im.source.object || im.done || im.lead_bits || !im.pending.empty() ||
       im.dsax || im.dsay || !im.rrw || !im.total || im.total%im.rrw)return false;
    if(!record_native_image(im.source,im.rrw,im.total/im.rrw,im.dpsm,im.dbp,im.dbw,{bytes,count},false))return false;
    im.done=im.total;return true;
}

bool load_native_palette(std::uint64_t tex0,std::uint64_t texclut) {
    const auto psm=unsigned(tex0>>20)&63u,cpsm=unsigned(tex0>>51)&15u;
    const bool eight=psm==PSMT8 || psm==PSMT8H;
    const bool four=psm==PSMT4 || psm==PSMT4HL || psm==PSMT4HH;
    if(!eight && !four)return false;
    const auto cbp=unsigned(tex0>>37)&16383u,csa=unsigned(tex0>>56)&31u;
    const bool csm=(tex0>>55)&1u;
    const auto bw=csm ? unsigned(texclut)&63u : 1u;
    const auto x=csm ? unsigned(texclut>>6&63u)*16 : 0u,y=csm ? unsigned(texclut>>12)&1023u : 0u;
    const auto found=std::find_if(g_image_placements.begin(),g_image_placements.end(),[&](const auto &e) {
        return e.bp==cbp && e.bw==bw && e.image->format==cpsm;
    });
    if(found==g_image_placements.end())return false;
    const auto first=csm ? (csa*16)&511u : eight ? 0u : (csa&15u)*16;
    const auto order=csm ? owned_image::PaletteOrder::linear :
        eight ? owned_image::PaletteOrder::csm1_8 : owned_image::PaletteOrder::csm1_4;
    auto palette=g_native_images.load_palette(g_image_palette,*found->image,{first,eight?256u:16u,x,y,order});
    if(!palette)return false;
    g_palette_selection.reset();
    if(palette!=g_image_palette) {
        emit_all(); // previous palette consumers capture the previous lease
        g_image_palette=std::move(palette);g_image_palette_dirty=true;
    }
    const std::uint32_t rec[11]{g_clut_slot,g_clut_slot,cbp,cpsm,unsigned(csm),csa,unsigned(eight),bw,
        csm ? unsigned(texclut>>6)&63u : 0u,y,first|((eight?256u:16u)<<16)};
    hd_bind_sources();g_hd.palette_load(rec);
    if(g_battle_probe.tracking())g_battle_probe.palette_load(rec);
    g_current_clut.valid=false;g_native_clut_latches={};
    return true;
}

void invalidate_native_palette(const std::uint32_t *record) {
    g_palette_selection.reset();
    if(!g_image_palette)return;
    auto valid=g_image_palette->valid;
    const auto first=record[10]&65535u,count=record[10]>>16;
    for(unsigned i=0;i<count;++i)valid.reset((first+i)&511u);
    g_image_palette=g_native_images.intern_palette(g_image_palette->entries,valid);
    g_image_palette_dirty=false;
}

PaletteViewKey palette_view_key(const owned_image::Image &image,const scene_source::PaletteSource &source) {
    return {image.id,image.revision,source.first,source.count,source.row,source.column,std::uint32_t(source.order)};
}

owned_image::PalettePatch palette_patch(const scene_source::PaletteSource &source) {
    using Order=scene_source::PaletteSource::Order;
    const auto order=source.order==Order::linear ? owned_image::PaletteOrder::linear :
        source.order==Order::index4 ? owned_image::PaletteOrder::csm1_4 :
        source.order==Order::index8 ? owned_image::PaletteOrder::csm1_8 : static_cast<owned_image::PaletteOrder>(~0u);
    return {source.first,source.count,source.column,source.row,order};
}

owned_image::TextureLease bind_native_image(const std::uint32_t *s,const std::uint32_t *mip,scene_source::ImageSource source,
                                           const scene_source::PaletteSource &palette_source,
                                           std::span<const scene_source::ImageSource> mip_sources) {
    if(!(s[0]&2u) || (!source && g_image_placements.empty()))return {};
    const bool source_only=((source.object|palette_source.image.object)&at1_tim2_transfer::kNativeSourceBit)!=0 ||
        std::any_of(mip_sources.begin(),mip_sources.end(),[](const auto &image) {
            return (image.object&at1_tim2_transfer::kNativeSourceBit)!=0;
        });
    const auto refuse=[&]() -> owned_image::TextureLease {
        if(source_only)throw std::logic_error("source-only image has no complete native texture view");
        return {};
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
    texture.levels=mip ? std::min(7u,1+((mip[0]>>1)&7u)) : 1;
    texture.texa=s[20];texture.aem=s[0]&32768u;
    const auto psm=s[14];
    const bool four=psm==PSMT4 || psm==PSMT4HL || psm==PSMT4HH;
    const bool indexed=four || psm==PSMT8 || psm==PSMT8H;
    if(indexed) {
        texture.palette=g_image_palette;texture.palette_format=s[16];
        texture.palette_first=four ? (s[17]&15u)*16 : 0;
        if(palette_source) {
            const auto &key=palette_source.image;
            const auto source=g_native_images.find({key.object,key.part,key.bank});
            if(!source || source->format!=texture.palette_format)return refuse();
            const auto identity=palette_view_key(*source,palette_source);
            texture.palette=g_palette_views[identity].lock();
            if(!texture.palette) {
                texture.palette=g_native_images.load_palette({},*source,palette_patch(palette_source));
                g_palette_views[identity]=texture.palette;
            }
        }
        if(!texture.palette)return refuse();
        for(unsigned i=0;i<(four?16u:256u);++i)
            if(!texture.palette->valid[texture.palette_first+i])return refuse();
    }
    for(unsigned i=0;i<texture.levels;++i) {
        const auto bp=i ? mip[i]&16383u : s[12],bw=i ? (mip[i]>>14)&63u : s[13];
        const auto w=std::max(1u,(texture.width+(1u<<i)-1)>>i),h=std::max(1u,(texture.height+(1u<<i)-1)>>i);
        const auto identity=!i ? source : i<=mip_sources.size() ? mip_sources[i-1] : scene_source::ImageSource{};
        if(identity) {
            auto image=g_native_images.find({identity.object,identity.part,identity.bank});
            if(image) {
                // This owner cannot acquire another asset merely because its
                // legacy address now has a compatible placement. A partial
                // native view is resolved by the ordered address consumer.
                if(image->format!=psm || image->width<w || image->height<h)return refuse();
                texture.images[i]=std::move(image);
                continue;
            }
            if(identity.object&at1_tim2_transfer::kNativeSourceBit)
                throw std::logic_error("native mip image source is unavailable");
        }
        // Source-only assets have no physical placement, including mip levels
        // not explicitly supplied by their owner.
        if(source_only)return refuse();
        const auto found=std::find_if(g_image_placements.begin(),g_image_placements.end(),[&](const auto &e) {
            return e.bp==bp && e.bw==bw && e.image->format==psm && e.image->width>=w && e.image->height>=h;
        });
        if(found==g_image_placements.end())return refuse();
        texture.images[i]=found->image;
    }
    const auto key=texture.key();
    if(auto it=g_image_bindings.find(key);it!=g_image_bindings.end())if(auto value=it->second.lock())return value;
    auto value=std::make_shared<const owned_image::Texture>(std::move(texture));
    g_image_bindings[key]=value;
    return value;
}

void prepare_image_reader(const std::uint32_t *setup,const std::uint32_t *mip) {
    if(!(setup[0]&2u) || bind_native_image(setup,mip))return;
    // A remaining address-based consumer gets a snapshot only when needed.
    // Conservative range materialization is confined to this ABI boundary.
    materialize_images();
    materialize_palette();
}
