#include "native_image_binding.hpp"
#include "display/qmap_sheet.hpp"
#include <iostream>

namespace gpu=ps2::renderer::gpu;
namespace image=gpu::hw::native_image;
namespace scene=ps2::scene_source;

void check(bool value,const char *reason) {
    if(!value)throw std::runtime_error(reason);
}

gpu::hw::SceneWorldDraw tile(image::Registry &registry,unsigned id,unsigned w,unsigned h,
                             float x,float y,float right,float bottom,unsigned base,
                             std::span<const unsigned> alpha={},std::span<const unsigned> rgb={}) {
    gpu::hw::SceneWorldDraw draw;
    auto &source=draw.object;
    source.instance=id;source.lifetime=1;source.frame=1;
    source.resource=scene::field_qmap_resource|id;
    source.source.version=scene::qmap_version;source.source.kind=scene::qmap_rectangle;
    source.space=scene::WorldSpace::billboard;
    source.atlas_cell=std::array{0,0,int(w)-1,int(h)-1};
    source.image_source={id*2u,0,0};
    source.palette_source={{id*2u+1,0,0},0,256,0,0,scene::PaletteSource::Order::linear};

    std::vector<std::uint8_t> indices(w*h);
    for(unsigned i=0;i<indices.size();++i) indices[i]=i+1;
    std::array<std::uint32_t,256> entries{};
    for(unsigned i=0;i<indices.size();++i)
        entries[i+1]=((alpha.empty()?128u:alpha[i])<<24)+(rgb.empty()?base+i:rgb[i]);
    registry.upload(source.image_source,{w,h,0x13},indices);
    registry.upload(source.palette_source.image,{256,1,0},
                    {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries});
    auto texture=std::make_shared<image::Texture>();
    texture->width=w;texture->height=h;
    texture->images[0]=registry.find(source.image_source);
    texture->palette=registry.load_palette(*registry.find(source.palette_source.image),source.palette_source);
    draw.native_image=texture;

    auto mesh=std::make_shared<scene::WorldGeometry>();
    mesh->topology=scene::WorldTopology::rectangle;mesh->count=2;
    mesh->vertices[0].local={x,y,1};
    mesh->vertices[1].local={right,bottom,1};
    mesh->vertices[1].uv={float(w),float(h)};
    source.geometry=mesh;
    draw.setup[0]=2u|16u|16384u;
    draw.setup[7]=5u<<24;
    return draw;
}
unsigned sample(const gpu::hw::SceneWorldDraw &d,unsigned x,unsigned y) {
    const auto &t=*d.native_image;
    check(t.images[0]->raw_rgba(),"expected a direct-color apron");
    return t.images[0]->sample(y*t.width+x);
}

// Compare the continuous FST chart against a single untiled 6x5 image.
// The fixtures encode a distinct red value per texel at constant opacity.
template<class Tap>
float bilinear(float u,float v,Tap tap) {
    const int x=int(std::floor(u-.5f)),y=int(std::floor(v-.5f));
    const auto row=[&](int j) {
        return std::lerp(float(tap(x,j)),float(tap(x+1,j)),u-.5f-float(x));
    };
    return std::lerp(row(y),row(y+1),v-.5f-float(y));
}

void check_sheet(image::Registry &registry,std::array<gpu::hw::SceneWorldDraw,4> tiles) {
    constexpr unsigned red[5][6]={{10,11,40,41,42,43},{12,13,44,45,46,47},
        {80,81,120,121,122,123},{82,83,124,125,126,127},{84,85,128,129,130,131}};
    gpu::detail::QmapSheets sheets;
    for(auto draw:tiles)sheets.bind(draw,registry);
    std::ranges::reverse(tiles);
    for(auto &draw:tiles) {
        draw.object.frame=3;
        sheets.bind(draw,registry);
        const auto &mesh=*draw.object.geometry;
        const auto start=mesh.vertex(0).local[0]<mesh.vertex(1).local[0]?0u:1u;
        const auto &a=mesh.vertex(start),&b=mesh.vertex(1-start);
        const auto &uv=draw.object.uv_transform;
        check(((draw.setup[7]>>24)&15)==10,"missing region clamp at sheet joint");
        const auto addressed=[&](int x,int y) {
            const auto clamp=[](int coord,unsigned bounds) {
                return unsigned(std::clamp(coord,int(bounds&65535u),int(bounds>>16)));
            };
            return sample(draw,clamp(x,draw.setup[18]),clamp(y,draw.setup[19]))&255u;
        };
        // Include both panels' limits at every shared edge and at the
        // four-way corner, plus all sixteenth-texel phases between them.
        for(float y=a.local[1];y<=b.local[1];y+=1.f/16)
        for(float x=a.local[0];x<=b.local[0];x+=1.f/16) {
            const auto expected=bilinear(x,y,[&](int i,int j) {
                return red[std::clamp(j,0,4)][std::clamp(i,0,5)];
            });
            const auto u=(x-a.local[0])*uv[0]+uv[2],v=(y-a.local[1])*uv[1]+uv[3];
            check(bilinear(u,v,addressed)==expected,"discontinuity in filtered sheet");
        }
    }
}

// A foreground layer has a clear silhouette. Only two adjacent opaque
// pairs certify a full bilinear footprint across the common edge.
void check_contour(image::Registry &registry,bool transpose) {
    const unsigned w=transpose?8:4,h=transpose?4:8;
    const auto offset=[&](unsigned x,unsigned y){return transpose?x*w+y:y*w+x;};
    std::array<unsigned,32> a{},b{};
    a.fill(128);b.fill(128);
    for(unsigned x=0;x<4;++x)a[offset(x,0)]=b[offset(x,0)]=0;
    a[offset(3,4)]=0;
    b[offset(0,5)]=0;
    b[offset(0,6)]=64;
    auto left=tile(registry,35,w,h,0,0,w,h,10,a);
    const auto other=[&](unsigned id) {
        return tile(registry,id,w,h,transpose?0:w,transpose?h:0,transpose?w:2*w,transpose?2*h:h,160,b);
    };
    auto right=other(36);
    gpu::detail::QmapSheets sheets;
    auto cold=left;sheets.bind(cold,registry);
    sheets.bind(right,registry);sheets.bind(left,registry);
    check(left.native_image!=cold.native_image && right.native_image->width==w+2,"opaque foreground edge skipped");
    const auto tap=[&](const auto &draw,unsigned x,unsigned y) {
        return transpose?sample(draw,y,x):sample(draw,x,y);
    };
    for(unsigned i=0;i<8;++i) {
        const unsigned p=offset(3,i),q=offset(0,i);
        const unsigned src=(a[p]<<24)+10+p,dst=(b[q]<<24)+160+q;
        const bool shared=i>=1 && i<=3;
        check(tap(left,4,i+1)==src && tap(right,1,i+1)==dst,"changed source color or alpha");
        check(tap(left,5,i+1)==(shared?dst:src) && tap(right,0,i+1)==(shared?src:dst),
              "contour borrowed hidden, fractional or isolated RGB");
    }
    // Neither an isolated opaque texel nor a signed effect can join a sheet.
    for(unsigned mode:{0u,1u}) {
        b[offset(0,2)]=mode?128:0;
        b[offset(2,2)]=mode?129:128;
        gpu::detail::QmapSheets isolated;
        auto neighbor=other(37+mode),fresh=cold;
        isolated.bind(neighbor,registry);isolated.bind(fresh,registry);
        check(fresh.native_image==cold.native_image,"uncertified foreground joined sheet");
    }
}

scene::Camera room_camera() {
    scene::Camera camera{};
    camera.identity=camera.sample=camera.generation=1;
    camera.view={{{1,0,0,0},{0,1,0,0},{0,0,1,0},{0,0,0,1}}};
    camera.projection={{{1280,0,0,0},{0,1280,0,0},{0,0,-1280,0},{0,0,0,1024}}};
    return camera;
}

// One packed page contains three consecutive sections of a painting and
// unrelated pixels. The two terminal tiles are shorter than the main tile.
void check_cells(image::Registry &registry) {
    using Draw=gpu::hw::SceneWorldDraw;
    std::array<unsigned,80> alpha{};
    alpha.fill(128);
    alpha[0]=255; // This effect belongs to a different cell.
    const auto page=tile(registry,80,10,8,0,0,10,8,20,alpha);
    const auto cell=[&](unsigned id,int u,int v,int w,int h,float x,float y) {
        auto draw=page;
        auto &d=draw.object;
        d.instance=id;
        d.source.camera=room_camera();
        d.billboard={{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
        d.atlas_cell=std::array{u,v,u+w-1,v+h-1};
        auto mesh=std::make_shared<scene::WorldGeometry>(*d.geometry);
        mesh->vertices[0].uv={float(u),float(v)};
        mesh->vertices[1].uv={float(u+w),float(v+h)};
        mesh->vertices[0].local={x,y,-float(h)/3.6f,1};
        mesh->vertices[1].local={x+w,y+h,0,1};
        d.geometry=mesh;
        return draw;
    };
    const auto a=cell(81,1,1,4,4,0,0);
    const auto b=cell(82,6,2,2,3,4,0);
    const auto c=cell(83,1,5,3,2,0,4);
    gpu::detail::QmapSheets sheets;
    const auto bind=[&](Draw draw) {
        sheets.bind(draw,registry);
        return draw;
    };
    check(bind(a).native_image==page.native_image,"cold atlas tile sampled an unrelated sprite");
    auto right=bind(b),bottom=bind(c),center=bind(a);
    check(center.object.uv_transform==std::array{1.f,1.f,0.f,0.f} &&
          center.object.atlas_cell==std::array{0,0,5,5} && center.setup[19]==(5u<<16),
          "identity atlas transform kept the old bounds");
    check(right.object.uv_transform==std::array{1.f,1.f,-5.f,-1.f} &&
          right.native_image->width==4 && right.native_image->height==5 &&
          bottom.object.uv_transform==std::array{1.f,1.f,0.f,-4.f},
          "terminal cell kept its page dimensions");
    const auto rgba=[](int x,int y){return 0x80000000u+20+x+y*10;};
    for(int y=1;y<=4;++y)for(int x=1;x<=4;++x)
        check(sample(center,x,y)==rgba(x,y),"atlas interior changed");
    for(int i=1;i<=3;++i) {
        check(sample(center,5,i)==rgba(6,i+1) && sample(right,0,i)==rgba(4,i),"cropped X joint");
        check(sample(center,i,5)==rgba(i,5) && sample(bottom,i,0)==rgba(i,4),"cropped Y joint");
    }
    check(sample(center,5,4)==rgba(4,4) && sample(center,4,5)==rgba(4,4) &&
          sample(center,5,5)==rgba(4,4),"short edge read past its own atlas cell");
    check(bind(a).native_image==center.native_image,"identical atlas apron rebuilt");
    // A different cell of the same image and palette must invalidate the
    // old footprint without overwriting an already submitted direct view.
    bind(cell(82,8,2,2,3,4,0));
    auto next=bind(a);
    check(sample(next,5,1)==rgba(8,2) && sample(center,5,1)==rgba(6,2),"stale atlas apron");
    for(unsigned mode=0;mode<9;++mode) {
        gpu::detail::QmapSheets test;
        auto peer=b,main=a;
        auto mesh=std::make_shared<scene::WorldGeometry>(*peer.object.geometry);
        if(mode==0)mesh->vertices[0].local[2]+=.01f;
        if(mode==1)mesh->vertices[0].uv[0]+=.0625f;
        if(mode==2)peer.object.tint^=1;
        if(mode==3)peer.object.fog+=1;
        if(mode==4)peer.object.atlas_cell=std::array{6,2,10,4};
        if(mode==5)main.object.source.camera.projection[2][3]=.1f;
        if(mode==6)for(auto &v:mesh->vertices)v.local[0]+=.0625f;
        peer.object.geometry=mesh;
        test.bind(peer,registry);
        if(mode>=7) {
            auto second=cell(84,8,2,2,3,4,mode==7?0:1);
            test.bind(second,registry);
        }
        test.bind(main,registry);
        check(main.native_image==page.native_image,"uncertified or ambiguous atlas edge");
    }
    bind(cell(84,6,2,2,3,4,0));
    auto conflict=bind(a);
    check(sample(conflict,5,1)==rgba(4,1) && sample(conflict,1,5)==rgba(1,5),
          "competing horizontal donors removed an unambiguous vertical joint");
    // A packed four-bit neighbour must read odd and even nibbles through
    // the palette. Preserve local alpha at a translucent contact.
    constexpr std::array<unsigned,12> alphas{128,128,128,128,128,128,128,128,64,128,128,128};
    auto p4=tile(registry,85,4,3,4,0,8,3,100,alphas);
    constexpr std::array<std::uint8_t,6> packed{0x21,0x43,0x65,0x87,0xa9,0xcb};
    registry.upload(p4.object.image_source,{4,3,0x14},packed);
    auto image=std::make_shared<image::Texture>(*p4.native_image);
    image->images[0]=registry.find(p4.object.image_source);
    p4.native_image=image;
    // A filled rectangle can still have a translucent edge. Full packed
    // pages need the same 2x2 proof as a cell within a larger atlas.
    for(bool packed_left:{false,true}) {
        auto full=tile(registry,86,4,3,0,0,4,3,20);
        if(packed_left) {
            registry.upload(full.object.image_source,{4,3,0x14},packed);
            auto t=std::make_shared<image::Texture>(*full.native_image);
            t->images[0]=registry.find(full.object.image_source);
            full.native_image=t;
        }
        auto peer=p4;
        gpu::detail::QmapSheets test;
        test.bind(full,registry);test.bind(peer,registry);test.bind(full,registry);
        check(sample(full,5,1)==0x80000064 && sample(full,5,2)==0x80000068 &&
              sample(peer,0,1)==0x80000017 && sample(peer,0,2)==0x8000001b,
              "lost an opaque contact on a packed page");
        check(sample(full,5,3)==0x8000001f && sample(peer,0,3)==0x4000006c,
              "full packed page borrowed a translucent contact");
    }
    // Continuous full-page backgrounds also occur at 127/128 opacity.
    std::array<unsigned,12> soft{};
    soft.fill(127);
    auto first=tile(registry,87,4,3,0,0,4,3,20,soft);
    auto second=tile(registry,88,4,3,4,0,8,3,100,soft);
    gpu::detail::QmapSheets background;
    background.bind(first,registry);background.bind(second,registry);
    check(sample(second,0,3)==0x7f00001f,"split a continuous 8-bit background");
    p4.object.source.camera=a.object.source.camera;
    p4.object.billboard=a.object.billboard;
    auto mesh=std::make_shared<scene::WorldGeometry>(*p4.object.geometry);
    mesh->vertices[0].local[2]=-3.f/3.6f;
    mesh->vertices[1].local[2]=0;
    p4.object.geometry=mesh;
    auto left=a;
    gpu::detail::QmapSheets mixed;
    mixed.bind(left,registry);mixed.bind(p4,registry);mixed.bind(left,registry);
    check(sample(left,5,1)==0x80000064 && sample(left,5,2)==0x80000068 &&
          sample(left,5,3)==rgba(4,3),"mixed palette apron crossed a translucent edge");
    check(sample(p4,0,1)==rgba(4,1) && sample(p4,0,3)==0x4000006c &&
          sample(p4,2,1)==0x80000065,"packed source or alpha mismatch");
}

// An occluding cutout is a second copy of part of the room painting.
// The closest integer placement is wrong along X. Only the picture
// distinguishes the four nearby alignments.
void check_registration(image::Registry &registry) {
    auto back=tile(registry,50,12,10,0,0,24,20,20);
    // A room billboard encodes a depth gradient even on full-image panels.
    auto ramp=std::make_shared<scene::WorldGeometry>(*back.object.geometry);
    ramp->vertices[0].local[2]=-20.f/3.6f;
    ramp->vertices[1].local[2]=0;
    back.object.geometry=ramp;
    std::array<unsigned,120> alpha{};
    alpha.fill(128);
    for(unsigned y=0;y<10;++y)alpha[12*y]=0;
    alpha[12*4+1]=64; // translucent gutter
    alpha[12*5+2]=0;  // silhouette
    auto front=tile(registry,51,12,10,0,0,24,20,20,alpha);
    const auto camera=room_camera();
    for(auto *d:{&back.object,&front.object}) {
        d->source.camera=camera;
        d->anchor={0,0,0,1};
        d->billboard={{{1,0,0,0},{0,1,0,0},{0,0,1,0}}};
    }
    auto &cut=front.object;
    cut.source.kind=scene::qmap_quad;
    cut.atlas_cell=std::array{2,2,9,7};
    cut.anchor={-1.6f,.4f,30,1};
    auto quad=std::make_shared<scene::WorldGeometry>();
    quad->count=4;quad->topology=scene::WorldTopology::strip;
    for(unsigned i=0;i<4;++i) {
        const float u=i&1?10:2,v=i&2?8:2;
        quad->vertices[i].local={2*u,2*v,u-v,1};
        quad->vertices[i].uv={u,v};
    }
    cut.geometry=quad;
    gpu::detail::QmapSheets sheets;
    auto first=front;sheets.bind(first,registry);
    check(first.object.anchor==cut.anchor,"a lone depth mask moved");
    auto panel=back;sheets.bind(panel,registry);
    auto aligned=front;sheets.bind(aligned,registry);
    check(aligned.object.anchor==scene::Vector{0,0,30,1},
          "cutout missed the underlying image");
    check(aligned.object.anchor[2]==30 && aligned.object.geometry==quad &&
          aligned.object.atlas_cell==std::array{0,0,9,7},"changed the local depth or lost the padded chart");
    check(aligned.object.uv_transform==std::array{1.f,1.f,-1.f,-1.f} &&
          aligned.native_image->width==10 && aligned.native_image->height==8 &&
          aligned.setup[18]==(9u<<16) && aligned.setup[19]==(7u<<16),"cutout chart bounds");
    for(unsigned y=0;y<8;++y)for(unsigned x=0;x<10;++x) {
        const auto row=std::clamp(y+1,2u,7u);
        const auto col=std::clamp(x+1,2u,9u);
        // Only the left guard is isolated from other cells. Its opaque
        // pairs are on rows 2/3 and 6/7. No tap may change coverage.
        const bool guard=x==0 && row!=4 && row!=5;
        const auto index=row*12+col;
        const auto expected=(alpha[index]<<24)+20+index-unsigned(guard);
        check(sample(aligned,x,y)==expected,"cutout guard leaked RGB or changed alpha");
    }
    auto pan=front;pan.object.source.camera.view[3][0]=42;
    sheets.bind(pan,registry);
    check(pan.native_image==aligned.native_image && pan.object.anchor==aligned.object.anchor,
          "camera pan rebuilt the same registration");
    // Sixteen different indices can encode just one colour. The sparse
    // pattern has a unique translation, even for a flat-colour palette.
    for(unsigned colors:{1u,3u,4u}) {
        std::array<unsigned,120> mask{},rgb{};
        for(unsigned i=0;i<16;++i) {
            const auto at=(2+i/4*2)*12+2+i%4*2;
            mask[at]=128;
            rgb[at]=1+i%colors;
        }
        auto painting=tile(registry,90,12,10,0,0,24,20,0,{},rgb);
        auto overlay=tile(registry,91,12,10,0,0,24,20,0,mask,rgb);
        painting.object.source=back.object.source;
        painting.object.anchor=back.object.anchor;
        painting.object.billboard=back.object.billboard;
        overlay.object.source=cut.source;
        overlay.object.anchor=cut.anchor;
        overlay.object.billboard=cut.billboard;
        overlay.object.atlas_cell=std::array{2,2,9,9};
        auto square=std::make_shared<scene::WorldGeometry>(*quad);
        for(auto &v:square->vertices)if(v.uv[1]==8){v.uv[1]=10;v.local[1]=20;}
        overlay.object.geometry=square;
        gpu::detail::QmapSheets test;
        test.bind(painting,registry);test.bind(overlay,registry);
        check(overlay.object.anchor==(colors==4?scene::Vector{0,0,30,1}:cut.anchor),
              "counted palette aliases as distinct matching colours");
    }
    // A one-texel rim on the outside of the page cannot prove isolation
    // with an empty separator. Require proof on each axis independently.
    for(unsigned mode=0;mode<3;++mode) {
        const int inset=mode==2?2:1;
        std::array<unsigned,120> opacity{};
        opacity.fill(128);
        if(mode==2)for(int i=0;i<12;++i)opacity[i]=opacity[108+i]=0;
        auto rim=tile(registry,70+mode,12,10,0,0,24,20,20,opacity);
        rim.object.source=cut.source;
        rim.object.anchor=cut.anchor;
        rim.object.billboard=cut.billboard;
        if(mode==1) {
            // The top strip is unrelated. The bottom has only a tie.
            // Neither should leak, even with both vertical guards valid.
            std::array<std::uint8_t,120> indices{};
            for(unsigned i=0;i<indices.size();++i)indices[i]=i+1;
            std::fill_n(indices.begin(),12,32);
            std::fill_n(indices.begin()+109,5,32);
            const auto key=scene::ImageSource{180,0,0};
            registry.upload(key,{12,10,0x13},indices);
            rim.object.image_source=key;
            auto t=std::make_shared<image::Texture>(*rim.native_image);
            t->images[0]=registry.find(key);
            rim.native_image=t;
        }
        rim.object.atlas_cell=std::array{1,inset,10,9-inset};
        auto mesh=std::make_shared<scene::WorldGeometry>(*quad);
        for(unsigned i=0;i<4;++i) {
            const float u=i&1?11.f:1.f,v=float(i&2?10-inset:inset);
            mesh->vertices[i].local={2*u,2*v,u-v,1};
            mesh->vertices[i].uv={u,v};
        }
        rim.object.geometry=mesh;
        gpu::detail::QmapSheets test;
        panel=back;test.bind(panel,registry);
        test.bind(rim,registry);
        check(rim.object.anchor==scene::Vector{0,0,30,1},"lost registration on a page boundary");
        const auto red=[&](int x,int y){return sample(rim,x,y)&255u;};
        const int last=11-2*inset;
        for(int x=1;x<=10;++x) {
            check(red(x,0)==unsigned(20+x+12*(inset-1+(mode==1))),"top strip admission");
            check(red(x,last)==unsigned(20+x+12*(10-inset-(mode==1))),"bottom strip admission");
        }
        for(int y=1;y<last;++y) {
            const unsigned origin=20+12*(y+inset-1);
            const unsigned clamp=mode==2?1:0; // six pairs alone cannot prove registration
            check(red(0,y)==origin+clamp && red(11,y)==origin+11-clamp,"left/right strip admission");
        }
        check(red(0,0)!=20 && red(11,last)!=139,"unproven diagonal read");
    }
    // Two pieces of one cutout can have very different overlap with the
    // same background panel. Here just 23 of 47 opaque samples match, but
    // 23 of the 30 samples actually on that panel match unambiguously.
    for(unsigned offset:{5u,7u}) {
        std::array<unsigned,120> backdrop{};
        backdrop.fill(128);
        std::fill_n(backdrop.begin()+24,5,64);
        std::fill_n(backdrop.begin()+36,2,64);
        auto part=tile(registry,60+offset,12,10,0,0,24,20,20+offset,backdrop);
        part.object.source.camera=camera;
        part.object.anchor=back.object.anchor;
        part.object.billboard=back.object.billboard;
        gpu::detail::QmapSheets split;
        split.bind(part,registry);
        for(float error:{-1.f,1.f}) {
            auto piece=front;
            piece.object.anchor[0]=2.f*(error-float(offset));
            const auto before=piece.object.anchor;
            split.bind(piece,registry);
            if(offset==5)
                check(piece.object.anchor==scene::Vector{-10,0,30,1},"partial panel lost a registered half");
            else check(piece.object.anchor==before,"a small intersection moved the whole mask");
        }
    }
    for(unsigned mode=0;mode<7;++mode) {
        panel=back;sheets.bind(panel,registry);
        auto other=front;
        if(mode==0)other.object.source.camera.projection[2][3]=1;
        if(mode==1)other.object.source.camera.identity++;
        if(mode==2)other.object.frame++;
        if(mode==3)other.object.anchor[0]=-2.25f;
        if(mode==5)other.object.instance=back.object.instance;
        if(mode==6)other.object.source.camera.view[0][0]=1.01f;
        if(mode==4) {
            auto different=tile(registry,52,12,10,0,0,24,20,190);
            other.native_image=different.native_image;
            other.object.image_source=different.object.image_source;
            other.object.palette_source=different.object.palette_source;
        }
        const auto anchor=other.object.anchor;
        sheets.bind(other,registry);
        check(other.object.anchor==anchor,"reused a stale registration or mismatched the chart");
    }
    panel=back;sheets.bind(panel,registry);
    panel=back;panel.object.instance=53;
    sheets.bind(panel,registry);
    auto ambiguous=front;sheets.bind(ambiguous,registry);
    check(ambiguous.object.anchor==cut.anchor,"guessed between two matching layers");
    registry.release_object(back.object.image_source.object);
    auto retired=front;sheets.bind(retired,registry);
    check(retired.object.anchor==cut.anchor,"registered against a retired panel");
}

int main() try {
    image::Registry registry;
    check_cells(registry);
    check_registration(registry);
    check_contour(registry,false);
    check_contour(registry,true);
    gpu::detail::QmapSheets sheets;
    const auto a=tile(registry,10,2,2,0,0,2,2,10);
    const auto b=tile(registry,11,4,2,2,0,6,2,40);
    const auto c=tile(registry,12,2,3,0,2,2,5,80);
    const auto d=tile(registry,13,4,3,2,2,6,5,120);
    check_sheet(registry,{a,b,c,d});
    // Swapping both positions and UVs preserves the complete chart.
    auto peer_mesh=std::make_shared<scene::WorldGeometry>(*b.object.geometry);
    std::swap(peer_mesh->vertices[0],peer_mesh->vertices[1]);
    auto reversed=b;reversed.object.geometry=peer_mesh;
    check_sheet(registry,{a,reversed,c,d});
    check(peer_mesh->vertex(0).uv[0]==4,"sheet rewrote source vertex order");
    // Reversing only the texture would require different border texels.
    auto flipped=std::make_shared<scene::WorldGeometry>(*b.object.geometry);
    std::swap(flipped->vertices[0].uv,flipped->vertices[1].uv);
    auto reflected=b;reflected.object.geometry=flipped;
    gpu::detail::QmapSheets isolated;
    isolated.bind(reflected,registry);
    auto neighbor=a;isolated.bind(neighbor,registry);
    check(neighbor.native_image==a.native_image,"mirrored source joined an ascending sheet");
    auto first=a;sheets.bind(first,registry);
    check(first.native_image==a.native_image,"cold publication read ahead");
    for(auto q:{b,c,d})sheets.bind(q,registry);
    auto center=a;sheets.bind(center,registry);
    check(center.native_image->width==4 && center.native_image->height==4,"mixed dimensions left an uncorrected 2D sheet joint");
    check(sample(center,3,2)==0x8000002cu && sample(center,2,3)==0x80000051u &&
          sample(center,3,3)==0x80000078u && sample(center,2,2)==0x8000000du,"neighbor apron sampled the wrong corner or changed interior");
    auto diagonal=d;sheets.bind(diagonal,registry);
    check(sample(diagonal,0,0)==0x8000000du && sample(diagonal,3,0)==0x8000002eu &&
          sample(diagonal,0,3)==0x80000055u,"negative-side apron ignored the neighbor's own dimensions");

    gpu::detail::QmapSheets rejected;
    auto bad=tile(registry,14,4,2,2,0,4,2,170);
    rejected.bind(bad,registry);
    auto fresh=a;rejected.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"different texel pitch joined a sheet");
    gpu::detail::QmapSheets partial;
    auto half=tile(registry,15,4,2,2,1,6,3,200);
    partial.bind(half,registry);
    fresh=a;partial.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"partially overlapping edge joined a sheet");
    gpu::detail::QmapSheets lonely_corner;
    auto corner=d;lonely_corner.bind(corner,registry);
    fresh=a;lonely_corner.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"a diagonal alone joined a sheet");
    gpu::detail::QmapSheets separate;
    auto other=b;other.object.anchor[2]=1;separate.bind(other,registry);
    fresh=a;separate.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"foreign layer joined a sheet");

    // A picture can be replayed after its panel changes use. The old
    // texture remains resident, but the old placement is no longer a peer.
    for(unsigned mode=0;mode<4;++mode) {
        gpu::detail::QmapSheets changed;
        auto peer=b;changed.bind(peer,registry);
        auto retained=a;changed.bind(retained,registry);
        check(sample(retained,3,2)==0x8000002cu,"failed to establish peer");
        peer=b;peer.object.frame=3;
        if(mode==0)peer.object.atlas_cell.reset();
        if(mode==1)peer.setup[0]&=~16384u;
        if(mode==2)peer.native_image.reset();
        if(mode==3)peer.object.source.kind=scene::qmap_quad;
        changed.bind(peer,registry);
        fresh=a;fresh.object.frame=3;changed.bind(fresh,registry);
        check(fresh.native_image==a.native_image,"ineligible publication left stale neighbor RGB");
        check(sample(retained,3,2)==0x8000002cu,"panel change rewrote a retained picture");
        peer=b;peer.object.frame=5;changed.bind(peer,registry);
        fresh=a;fresh.object.frame=5;changed.bind(fresh,registry);
        check(sample(fresh,3,2)==0x8000002cu,"recertified panel did not rejoin");
    }

    gpu::detail::QmapSheets history;
    auto peer=b;peer.object.frame=0;history.bind(peer,registry);
    fresh=a;fresh.object.frame=5;history.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"cold panel inherited unrelated frame zero");
    peer=b;peer.object.frame=5;history.bind(peer,registry);
    fresh=a;fresh.object.frame=8;history.bind(fresh,registry);
    check(sample(fresh,3,2)==0x8000002cu,"interleaved layer lost its own prior publication");

    // TextureViews can intern equivalent palette colors from two distinct
    // uploads. Only the currently selected publication certifies a neighbor.
    const auto alias=tile(registry,20,4,2,2,0,6,2,40);
    check(alias.native_image->palette==b.native_image->palette,"palette alias not interned");
    gpu::detail::QmapSheets aliases;
    peer=b;aliases.bind(peer,registry);
    peer=b;peer.object.palette_source=alias.object.palette_source;aliases.bind(peer,registry);
    fresh=a;aliases.bind(fresh,registry);
    check(sample(fresh,3,2)==0x8000002cu,"identical palette changed the chart");
    registry.release_object(alias.object.palette_source.image.object);
    fresh=a;aliases.bind(fresh,registry);
    check(fresh.native_image==a.native_image,"retired palette alias inherited a live receipt");
    registry.release_object(b.object.image_source.object);
    center=a;sheets.bind(center,registry);
    check(sample(center,3,2)==0x8000000du,"retired neighbor RGB was reused");
    std::cout<<"PASS mixed QMap source dimensions, both axes, corner, guards and lifetime\n";
} catch(const std::exception &e) {
    std::cerr<<e.what()<<'\n';return 1;
}
