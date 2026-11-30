// Included by the production runtime fixture inside its test namespace.
// Every trial renders the same payload through an ordinary IMAGE transfer and
// the authenticated source-resource entry point. Pixels are also checked
// against independent integer color and palette expectations.
namespace native_image_pixels {
constexpr U image_base=320u*32u, second_base=322u*32u, palette_base=328u*32u;
constexpr std::uint64_t object=0xadeae0;
constexpr U width=8,height=4;

U pitch(U format) { return format==PSMT8 || format==PSMT4 ? 2u : 1u; }
U bits(U format) {
    switch(format) {
    case PSMCT32:return 32;
    case PSMCT24:return 24;
    case PSMCT16:case PSMCT16S:return 16;
    case PSMT8:return 8;
    case PSMT4:return 4;
    default:throw std::runtime_error("unexpected fixture image format");
    }
}
std::vector<std::uint8_t> payload(std::span<const U> samples,U format) {
    const auto bpp=bits(format);
    std::vector<std::uint8_t> bytes((samples.size()*bpp+7)/8);
    for(std::size_t i=0;i<samples.size();++i)
        for(U bit=0;bit<bpp;++bit)
            if((samples[i]>>bit)&1u) bytes[(i*bpp+bit)/8]|=std::uint8_t(1u<<((i*bpp+bit)&7u));
    return bytes;
}
void upload_image(bool native,U base,U format,U w,U h,std::span<const U> samples,
                  U part=0,U bank=0,std::uint64_t source=object,U x=0,U y=0) {
    need(samples.size()==std::size_t(w)*h,"fixture upload extent mismatch");
    auto bytes=payload(samples,format);
    if(native) {
        need(!x && !y,"source image publication cannot be a partial transfer");
        publish_image({{source,part,bank},w,h,format,base,pitch(format)*64u,bytes});
        return;
    }
    State transfer{};
    transfer.bitbltbuf=(std::uint64_t(base)<<32)|(std::uint64_t(pitch(format))<<48)|
        (std::uint64_t(format)<<56);
    transfer.trxpos=(std::uint64_t(x)<<32)|(std::uint64_t(y)<<48);
    transfer.trxreg=w|(std::uint64_t(h)<<32);
    image_begin(transfer);
    image_data(bytes.data(),bytes.size());
}
std::uint64_t texture(U base,U format,U clut_base=palette_base,U csa=0,U csm=0,U cpsm=PSMCT32) {
    return base|(std::uint64_t(pitch(format))<<14)|(std::uint64_t(format)<<20)|
        (3ull<<26)|(2ull<<30)|(1ull<<34)|(1ull<<35)|
        (std::uint64_t(clut_base)<<37)|(std::uint64_t(cpsm)<<51)|
        (std::uint64_t(csm)<<55)|(std::uint64_t(csa)<<56);
}
void draw_image(U base,U format,U x=0,U y=0,std::uint64_t texa=0x8000000080ull,
                U csa=0,U csm=0,U cpsm=PSMCT32) {
    State state{};
    state.prim=0x116;state.prmodecont=state.colclamp=1;state.texa=texa;
    auto &context=state.ctx[0];
    context.frame=target/page|(1ull<<16);context.zbuf=1ull<<32;
    context.scissor=(63ull<<16)|(31ull<<48);
    context.tex0=texture(base,format,palette_base,csa,csm,cpsm);
    context.clamp=1u|(1u<<2); // clamp to the complete 8x4 source image
    std::array<Vertex,2> vertices{};
    for(auto &v:vertices) {v.r=v.g=v.b=v.a=128;v.q=1.f;}
    vertices[0].x=x*16;vertices[0].y=y*16;
    vertices[1].x=(x+width)*16;vertices[1].y=(y+height)*16;
    vertices[1].u=width*16;vertices[1].v=height*16;
    ++g_setup_generation;
    draw(state,vertices.data(),vertices.size());
}
void reset() {
    write_state(state_words(sentinel),1,palette(0x9fbc7031u));
    native_scene_extent(64*g_scale,32*g_scale,64,32,false,{});
}
std::vector<U> pixels() {
    Mirror result;
    download(result.bytes.data(),target,page);
    std::vector<U> linear(64*32);
    for(U y=0;y<32;++y)for(U x=0;x<64;++x)
        linear[y*64+x]=result.word(address32(target/256u,1,x,y));
    return linear;
}
void paint(std::vector<U> &expected,std::span<const U> image,U x=0,U y=0) {
    need(image.size()==width*height,"fixture expected image extent mismatch");
    for(U j=0;j<height;++j)for(U i=0;i<width;++i)expected[(y+j)*64+x+i]=image[j*width+i];
}
void check(std::span<const U> actual,std::span<const U> expected,const char *label) {
    need(actual.size()==expected.size(),"fixture pixel count mismatch");
    for(std::size_t i=0;i<actual.size();++i) if(actual[i]!=expected[i]) {
        std::fprintf(stderr,"%s at (%zu,%zu): got %#010x, expected %#010x\n",
                     label,i%64,i/64,actual[i],expected[i]);
        throw std::runtime_error(label);
    }
}
std::vector<U> colors(U count,U seed) {
    std::vector<U> result(count);
    for(U i=0;i<count;++i)result[i]=seed+i*0x0105070bu;
    return result;
}
U expanded(U raw,U format,std::uint64_t texa) {
    if(format==PSMCT32)return raw;
    const U ta0=U(texa)&255u,ta1=U(texa>>32)&255u;
    const bool aem=(texa&0x8000u)!=0;
    if(format==PSMCT24)return (raw&0xffffffu)|((aem && !(raw&0xffffffu)?0u:ta0)<<24);
    const U rgb=((raw&31u)<<3)|(((raw>>5)&31u)<<11)|(((raw>>10)&31u)<<19);
    const U alpha=raw&0x8000u?ta1:aem && !(raw&0x7fffu)?0u:ta0;
    return rgb|(alpha<<24);
}
struct Work {
    std::uint64_t uploads=g_dispatches[kUpload],palettes=g_dispatches[kLoadClut];
    void native_draw_finished(bool indexed=false) const {
        wait_idle();
        need(g_dispatches[kUpload]==uploads,"native image draw still dispatched a packed-memory upload");
        if(indexed)need(g_dispatches[kLoadClut]==palettes,"native image draw still dispatched a packed CLUT load");
    }
};

void formats() {
    struct Case {U format;std::uint64_t texa;};
    constexpr Case cases[]{{PSMCT32,0}, {PSMCT24,0xbe00000031ull},
        {PSMCT24,0xbe00008031ull}, {PSMCT16,0xbe00000031ull},
        {PSMCT16,0xbe00008031ull}, {PSMCT16S,0xbe00008031ull}};
    for(const auto &[format,texa]:cases) {
        auto raw=colors(width*height,0x01352617u);
        raw[0]=0;raw[1]=0x8000;raw[2]=0x7fff;raw[3]=0xffff;raw[4]=0xff000000;
        std::vector<U> image(raw.size());
        for(std::size_t i=0;i<raw.size();++i)image[i]=expanded(raw[i],format,texa);
        std::vector<U> expected(64*32,sentinel),reference;
        paint(expected,image);
        for(bool native:{false,true}) {
            reset();
            const Work work;
            upload_image(native,image_base,format,width,height,raw);
            draw_image(image_base,format,0,0,texa);
            if(native)work.native_draw_finished();else wait_idle();
            auto actual=pixels();
            check(actual,expected,"source-format/TEXA/AEM raster pixels");
            if(native)check(actual,reference,"native and IMAGE formats differ");else reference=std::move(actual);
        }
    }
}

void palettes() {
    const auto full=colors(256,0x43251709u),changed=colors(256,0x826b315du);
    const auto partial=colors(16,0xbac51753u),row=colors(16,0x2d953b17u);
    constexpr U choices[]{0,1,7,8,15,16,24,31,48,49,55,56,63,64,127,255};
    std::vector<U> eight(width*height),four(width*height);
    for(U i=0;i<eight.size();++i) {eight[i]=choices[i%std::size(choices)];four[i]=i%16;}
    std::vector<U> reference;
    for(bool native:{false,true}) {
        reset();
        const Work work;
        std::vector<U> expected(64*32,sentinel),latch=palette(0x9fbc7031u);
        const auto full_latch=[&](const std::vector<U> &source) {
            for(U k=0;k<256;++k) {
                const U j=(k&~0x18u)|((k&8u)<<1u)|((k&16u)>>1u);
                latch[k]=source[j];
            }
        };
        const auto paint_indices=[&](U x,bool is_four=false,U csa=0) {
            const auto &indices=is_four?four:eight;
            std::vector<U> image(indices.size());
            for(U i=0;i<indices.size();++i)image[i]=latch[(is_four?(csa&15u)*16:0)+indices[i]];
            paint(expected,image,x);
            draw_image(is_four?second_base:image_base,is_four?PSMT4:PSMT8,x,0,0x8000000080ull,csa);
        };
        upload_image(native,image_base,PSMT8,width,height,eight);
        upload_image(native,second_base,PSMT4,width,height,four,0,0,object+320);
        upload_image(native,palette_base,PSMCT32,16,16,full,1);
        load_clut(texture(image_base,PSMT8),0);full_latch(full);paint_indices(0);
        // Same immutable image/palette pair, with another draw still queued.
        load_clut(texture(image_base,PSMT8),0);paint_indices(8);
        upload_image(native,palette_base,PSMCT32,16,16,changed,1,1);
        load_clut(texture(image_base,PSMT8),0);full_latch(changed);paint_indices(16);
        upload_image(native,palette_base+32,PSMCT32,8,2,partial,1,2);
        load_clut(texture(second_base,PSMT4,palette_base+32,3),0);
        std::copy(partial.begin(),partial.end(),latch.begin()+48);paint_indices(24);
        upload_image(native,palette_base+64,PSMCT32,16,1,row,1,3);
        load_clut(texture(second_base,PSMT4,palette_base+64,7,1),1);
        std::copy(row.begin(),row.end(),latch.begin()+112);paint_indices(32,true,7);
        // The unselected upper half still belongs to the latched palette and
        // must survive a later full CSM1 load and a state-save consumer.
        load_clut(texture(second_base,PSMT4,palette_base+64,17,1),1);
        std::copy(row.begin(),row.end(),latch.begin()+272);
        // Reloading all 256 entries replaces the partial banks; earlier draws
        // must continue to consume their original latched palette versions.
        load_clut(texture(image_base,PSMT8),0);full_latch(changed);paint_indices(40);
        if(native)work.native_draw_finished(true);else wait_idle();
        auto actual=pixels();
        check(actual,expected,"indexed image and immutable CLUT raster pixels");
        if(native)check(actual,reference,"native and IMAGE palette lifetimes differ");else reference=std::move(actual);
        std::vector<U> saved,saved_palette;U saved_scale{};
        read_state(saved,saved_scale,saved_palette);
        check(saved_palette,latch,"state save lost native palette entries or inherited upper half");
    }
}

void lifetime() {
    const auto a=colors(width*height,0x35182543u),b=colors(width*height,0xa54b0371u),c=colors(width*height,0x812d83a7u);
    std::vector<U> reference;
    for(bool native:{false,true}) {
        reset();const Work work;
        std::vector<U> expected(64*32,sentinel);
        const auto issue=[&](U base,const std::vector<U> &image,U x,std::uint64_t id) {
            upload_image(native,base,PSMCT32,width,height,image,0,0,id);
            draw_image(base,PSMCT32,x);paint(expected,image,x);
        };
        issue(image_base,a,0,object);
        issue(image_base,b,8,object); // same owner, mutated bytes
        issue(second_base,b,16,object); // same owner, relocated source binding
        issue(image_base,c,24,object+320); // another owner reuses the address
        issue(image_base,b,32,object); // old owner is rebound before submit
        draw_image(image_base,PSMCT32,40);paint(expected,b,40);
        if(native)work.native_draw_finished();else wait_idle();
        auto actual=pixels();check(actual,expected,"queued image versions changed before their draws");
        if(native)check(actual,reference,"native image address reuse differs from IMAGE order");else reference=std::move(actual);
    }
}

void materialization() {
    const auto a=colors(width*height,0x35182543u),b=colors(width*height,0xa54b0371u);
    constexpr std::array<U,2> patch{0xf27bd513u,0x961738a9u};
    for(U boundary=0;boundary<3;++boundary) {
        std::vector<U> reference;
        for(bool native:{false,true}) {
            reset();
            upload_image(native,image_base,PSMCT32,width,height,a);
            auto expected_image=a;
            if(boundary==0) {
                draw_image(image_base,PSMCT32,0);
                // This unauthenticated partial writer must preserve every
                // texel outside its rectangle, including the old queued draw.
                upload_image(false,image_base,PSMCT32,2,1,patch,0,0,object,3,1);
                expected_image[width+3]=patch[0];expected_image[width+4]=patch[1];
                draw_image(image_base,PSMCT32,8);
            } else if(boundary==1) {
                State transfer{};
                transfer.bitbltbuf=image_base|(1ull<<16)|(std::uint64_t(second_base)<<32)|(1ull<<48);
                transfer.trxreg=width|(std::uint64_t(height)<<32);
                local_copy(transfer);
                upload_image(native,image_base,PSMCT32,width,height,b);
                draw_image(second_base,PSMCT32,0);
                draw_image(image_base,PSMCT32,8);expected_image=b;
                Mirror copy;
                download(copy.bytes.data(),second_base*256,page);
                for(U y=0;y<height;++y)for(U x=0;x<width;++x)
                    equal(copy.word(address32(second_base,1,x,y)),a[y*width+x],"local copy/readback lost native image pixels");
            } else {
                std::vector<U> saved,saved_palette;U saved_scale{};
                read_state(saved,saved_scale,saved_palette);
                for(U y=0;y<height;++y)for(U x=0;x<width;++x)
                    for(U sample=0;sample<saved_scale*saved_scale;++sample)
                        equal(saved[address32(image_base,1,x,y)/4*saved_scale*saved_scale+sample],a[y*width+x],
                              "state save omitted a native source image");
                upload_image(native,image_base,PSMCT32,width,height,b);
                draw_image(image_base,PSMCT32,0);wait_idle();
                write_state(saved,saved_scale,saved_palette);
                draw_image(image_base,PSMCT32,0);draw_image(image_base,PSMCT32,8);
            }
            wait_idle();
            std::vector<U> expected(64*32,sentinel);
            paint(expected,a);paint(expected,expected_image,8);
            auto actual=pixels();check(actual,expected,"native image boundary lost preserved or restored pixels");
            if(native)check(actual,reference,"native image compatibility boundary differs from IMAGE");else reference=std::move(actual);
        }
    }
}
} // namespace native_image_pixels
