// Offscreen Vulkan verification of the actual scene recorder, prepare and encoder.
// Reuse the headless device fixture and exact production GS setup/swizzle inputs.
#define main source_over_fixture_main
#include "pc_scene_source_over_wgpu.cpp"
#undef main

namespace ps2::gs::gpu::hw {
namespace {
using namespace at1::hud_packets;
using namespace live;

enum Case { Plain, Commit, EarlyPrepare, OwnerLoss, DisplayLoss, Reset, Missing, Reordered, Replay, Cull, Rewrite, BrokenHandle,
    Scale, ScaleDisplayLoss, ScaleReset, Retained, RetainedSealed, RetainedRevoked, RetainedReused };
constexpr at1::ui_coordinates::DisplayMetrics metrics{1365,767,1365,767,1};

std::vector<unsigned> portrait_run(Device &gpu, Case mode, bool wide, Family family, unsigned width, std::uint64_t id) {
    constexpr unsigned height = 767;
    constexpr unsigned other_bank = 0x1180;
    const unsigned pitch = (width * 4 + 255) & ~255u;
    const bool scale = mode==Scale || mode==ScaleDisplayLoss || mode==ScaleReset;
    const bool retained = mode==Retained || mode==RetainedSealed || mode==RetainedRevoked || mode==RetainedReused;
    scene_reset();
    scene_extent(width,height,640,448,wide);
    at1::window_ui::publish_display(metrics);
    const auto source_epoch = epoch.load();
    auto readback = gpu.buffer(std::size_t(pitch)*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    std::array<unsigned,120> setup{};
    State st{};
    st.colclamp = 1;
    auto &c = st.ctx[0];
    c.frame = 0x10a0000; // CT24 target
    c.scissor = 639ull << 16 | 447ull << 48;
    c.zbuf = 0x10a000118ull;
    make_setup(st, 6, setup.data());
    c.tex0 = 0x20158705dd30afc0ull & ~(15ull<<51); // T8/CT32 CLUT, exact point-cell phase
    c.alpha = 0x8000000044ull;
    c.test = 0x30000;
    make_setup(st, 0x156, setup.data()+40);
    c.tex0 = 0x20158705dd30afc0ull; // T8/CT16 bilinear, GS overbright source-over
    c.tex1 = 0x60;
    st.texa = 0x8000008080ull;
    make_setup(st, 0x156, setup.data()+80);

    auto submit = [&] {
        scene_prepare(nullptr);
        auto enc = wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);
        check(!scene_encode(enc,~0u,nullptr,nullptr),"scene encode");
        auto commands = wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(gpu.queue,1,&commands);
        scene_submitted();
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(enc);
    };
    const auto picture_of = [&](unsigned bank, std::uint64_t frame) {
        return scene_picture({bank,10,1,0,0,640,448,0,false,false,frame},true,true);
    };
    const auto paint_bank = [&](unsigned bank, bool clear = true) {
        auto stock = st;
        stock.ctx[0].frame = 0x10a0000u | (bank / 32);
        stock.ctx[0].test = 0;
        std::array<unsigned,40> words{};
        make_setup(stock,6,words.data());
        std::array<unsigned,56> prim{};
        const auto sprite = [](unsigned *r, float x, float y, float w, float h, unsigned color) {
            r[1]=1; r[13]=color;
            r[4]=std::bit_cast<unsigned>(x); r[5]=std::bit_cast<unsigned>(y);
            r[6]=std::bit_cast<unsigned>(w); r[7]=std::bit_cast<unsigned>(h);
        };
        sprite(prim.data(),0,0,640,448,0x00ac0820);
        sprite(prim.data()+28,20,30,50,50,0x00c6771a);
        SceneBatch b{};
        b.prims=prim.data()+(clear?0:28); b.prim_count=clear?2:1; b.setups=words.data(); b.setup_count=1;
        b.fbp=bank; b.fbw=10; b.fpsm=1; b.maxx=clear?639:69; b.maxy=clear?447:79;
        scene_batch(b,false);
    };
    if (retained) {
        paint_bank(other_bank);
        check(picture_of(other_bank,14824).width==width,"other bank did not own previous scanout");
        scene_seal(readback,pitch);
        scene_extent(width,height,640,448,wide);
        submit();
    }

    unsigned verified_moves=0;
    const auto stone_x = [&](unsigned n) {
        if (mode==Cull && n==10) return -96.f; // visible originally, completely culled if moved
        if (family==Family::portrait_left && n==7) return -1.25f; // visible but clipped after the move
        return 110.25f+11*n;
    };
    const auto check_prepare = [&](bool move) {
        auto v = LV.vertices;
        auto s = LV.setups;
        auto o = LV.ops;
        // Keep actual order (including the unmarked interposing primitive).
        unsigned phase_count=0, copy_count=0;
        for (std::size_t i=0; i<v.size(); i+=6) {
            const auto marked = v[i].a == 128 || v[i].a == 143;
            if (!move || !marked) continue;
            const auto setup_at = std::size_t(v[i].si)*kHwSetup;
            if (v[i].a == 128) {
                check(s[setup_at+41]&64u,"indexed cells did not admit");
                check(s[setup_at+47]==1u,"noncanonical original phase");
                s[setup_at+47] = family==Family::portrait_left ? std::uint32_t(-159) : 161u;
                ++phase_count;
            }
            const float dx = family==Family::portrait_left ? -80.f : 80.f;
            for (unsigned j=0;j<6;++j) v[i+j].x+=dx;
            ++verified_moves;
        }
        if (move) {
            for (auto &op : o) if (op.kind==LOp::Copy) {
                // Copies follow the four stone pieces in increasing original
                // ordinal. Compute from GS cells at the odd raster extent,
                // not by dragging the already rounded destination box.
                const auto n=7+copy_count++;
                const double x=stone_x(n);
                const double dx=family==Family::portrait_left ? -80.0 : 80.0;
                const double a=(80+0.75*std::floor(x)+dx)*width/640;
                const double b=(80+0.75*std::ceil(x+25.5)+dx)*width/640;
                const auto l=unsigned(std::max(0.0,std::floor(a)-1));
                const auto r=unsigned(std::min(double(width),std::ceil(b)+1));
                op.rect[0]=l; op.rect[2]=r-l;
            }
            check(phase_count==7 && copy_count==4 && verified_moves==11,"fixture did not cover 7 portrait / 4 stone");
        }
        scene_prepare(nullptr);
        check(v.size()==LV.vertices.size() && s==LV.setups && o.size()==LV.ops.size(),"record topology or setup changed");
        check(!std::memcmp(v.data(),LV.vertices.data(),v.size()*sizeof(Vtx)),"unexpected XY/depth/STQ/color/order at upload");
        for (std::size_t i=0;i<o.size();++i) {
            const auto &a=o[i],&b=LV.ops[i];
            check(a.kind==b.kind && a.after==b.after && a.g==b.g && a.src==b.src && a.run_first==b.run_first &&
                a.run_count==b.run_count && a.clear==b.clear && !std::memcmp(a.rect,b.rect,sizeof a.rect), "Copy/Draw/Seal order or rect changed");
        }
    };

    for (unsigned n=0;n<11;++n) {
        std::array<unsigned,56> prim{};
        const auto put = [&](unsigned i, unsigned si, float x,float y,float w,float h, unsigned rgba) {
            auto *r=prim.data()+28*i;
            r[0]=si; r[1]=1; r[11]=0xff00; r[13]=rgba; r[24]=si?16777215:0;
            r[4]=std::bit_cast<unsigned>(x); r[5]=std::bit_cast<unsigned>(y);
            r[6]=std::bit_cast<unsigned>(w); r[7]=std::bit_cast<unsigned>(h);
            r[15]=r[16]=std::bit_cast<unsigned>(8.f);
            r[18]=std::bit_cast<unsigned>(8.f+w*16); r[19]=std::bit_cast<unsigned>(8.f+h*16);
            r[20]=std::bit_cast<unsigned>(1.f);
        };
        if (!n) put(0,0,0,0,640,448,0x009f4c1e);
        if (n==4) put(0,0,3,3,8,8,0x00a58214); // sparse native sideband, not part of either arm
        const unsigned i=!n||n==4;
        put(i,n<7?1:2,n<7?110.f+11*n:stone_x(n),90.f+3*n,n<7?25.f:25.5f,23.f,
            n<7?0x80808080u:0x8f808080u);
        ScenePortrait ticket{i,{.owner=unsigned(0x1234 + (mode==OwnerLoss && n==10)),.family=family,.reserved=22,
            .frame=14824,.epoch=source_epoch,.display=metrics,
            .portrait={id,std::uint16_t(mode==Reordered && (n==9||n==10)?19-n:n),7}}};
        SceneBatch b{};
        b.prims=prim.data(); b.prim_count=i+1; b.setups=setup.data(); b.setup_count=3;
        b.fbw=10; b.fpsm=1; b.maxx=639; b.maxy=447;
        b.frame=15000+n; // renderer clock is unrelated to the carried source label
        if (mode!=Plain && !(mode==Missing && n==8)) b.portraits={&ticket,1};
        b.portrait_ordinals_valid=!(mode==Rewrite && n==10);
        scene_position(n);
        scene_batch(b,false);
        check(SC.valid,SC.reason);
        if (n==9 && mode==EarlyPrepare) { check_prepare(false); submit(); }
    }
    if (mode==BrokenHandle) {
        // Invalidate only the final handle while its prefix is otherwise valid.
        auto &group=scene_portraits.groups[0];
        check(group.count==11,"broken-handle control missed admission");
        group.pieces[10].copy=0;
    }
    if (scale || retained)
        check(std::any_of(scene_portraits.groups.begin(),scene_portraits.groups.end(),[](const auto &g){return g.count==11;}),
              "extent cases require all eleven handles before seal");
    auto picture=picture_of(retained ? other_bank : 0,14825);
    if (!wide) {
        // 4:3 sprite-only images need a triangle. The explicit selected Gen
        // lets the fixture observe the actual unshifted 4:3 scene attachment.
        check(SC.valid && SC.gen,"4:3 recording missing");
        SC.selection=SC.gen.get();
    } else check(picture.width==width,picture.reason);
    const auto *portrait_gen=SC.gen.get();
    if (retained) check(SC.selection!=portrait_gen,"test must seal the other bank before handing off portrait bank");
    scene_seal(readback,pitch);
    scene_extent(scale ? width*3/4 : width,scale ? height*3/4 : height,640,448,wide);
    if (mode==DisplayLoss || mode==ScaleDisplayLoss) {auto revised=metrics;++revised.revision;at1::window_ui::publish_display(revised);}
    if (mode==Reset || mode==ScaleReset) at1::hud_packets::reset();
    if (retained) {
        if (mode==RetainedRevoked) {
            // Canonical draw touches the bank, but without a new full clear
            // it cannot open a native generation. Its retained proof dies.
            paint_bank(0,false);
            check(!picture_of(0,14826).width,"revoked bank still eligible for scanout");
        } else if (mode==RetainedReused) {
            // Exercise normal slot rotation without submitting between
            // generations, so the old handles still index mutable arrays.
            paint_bank(2*other_bank);
            check(picture_of(2*other_bank,14826).width==width,"third bank did not open");
            scene_extent(width,height,640,448,wide);
            paint_bank(other_bank);
            check(picture_of(other_bank,14827).width==width,"fourth bank did not open");
            scene_extent(width,height,640,448,wide);
            paint_bank(0);
            check(picture_of(0,14828).width==width && SC.selection==portrait_gen,"fixture did not reuse the same Gen and target");
            scene_seal(readback,pitch);
        } else if (mode==RetainedSealed) {
            // A retained Gen can itself be selected and sealed before the
            // first prepare; that exact old wide copy survives the next 4:3 extent.
            check(picture_of(0,14826).width==width && SC.selection==portrait_gen,"could not seal the retained Gen");
            scene_seal(readback,pitch);
            scene_extent(width*3/4,height,640,448,false);
        }
        if (mode==RetainedRevoked || mode==RetainedReused) check_prepare(false);
        submit();
        if (mode==Retained) {
            check(picture_of(0,14826).width==width && SC.selection==portrait_gen,"next source did not select the exact retained Gen");
            scene_seal(readback,pitch);
            submit();
        }
    } else {
        if (mode!=Scale) check_prepare(wide && mode==Commit);
        submit();
    }

    WGPUMapAsyncStatus status=WGPUMapAsyncStatus_Aborted;
    auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode=WGPUCallbackMode_AllowProcessEvents; cb.userdata1=&status;
    cb.callback=[](WGPUMapAsyncStatus status,WGPUStringView,void *p,void *) {*static_cast<WGPUMapAsyncStatus *>(p)=status;};
    const auto bytes=std::size_t(pitch)*height;
    wgpuBufferMapAsync(readback,WGPUMapMode_Read,0,bytes,cb);
    wgpuDevicePoll(gpu.device,true,nullptr); wgpuInstanceProcessEvents(gpu.instance);
    check(status==WGPUMapAsyncStatus_Success,"portrait RGBA readback");
    const auto *words=static_cast<const unsigned *>(wgpuBufferGetConstMappedRange(readback,0,bytes));
    check(words,"portrait RGBA map");
    std::vector<unsigned> pixels;
    pixels.reserve(width*height);
    for (unsigned y=0;y<height;++y) pixels.insert(pixels.end(),words+y*pitch/4,words+y*pitch/4+width);
    wgpuBufferUnmap(readback); wgpuBufferRelease(readback);
    return pixels;
}

void bank_handoff(Device &gpu, bool wide) {
    constexpr unsigned width=853, height=480, pitch=(width*4+255)&~255u;
    constexpr unsigned bank_a=0, bank_b=0x1180, shared_z=0x2300;
    constexpr unsigned bg_a=0x284510, detail_a=0x1cf2bf, bg_b=0x415ca0, detail_b=0xf3842d, later_b=0x5967f7;
    const auto begin = [&] {
        scene_reset();
        scene_extent(width,height,640,448,wide);
        scene_position(0);
    };
    const auto draw = [&](unsigned bank, unsigned zbp, int x, int y, int w, int h,
                          unsigned color, unsigned z=0, bool tested=false, bool triangle=false) {
        State st{}; st.colclamp=1;
        auto &c=st.ctx[0];
        c.frame=0x10a0000u | bank/32;
        c.zbuf=(zbp/32) | 0x0a000000ull; // Z16S
        c.scissor=639ull<<16 | 447ull<<48;
        c.test=tested ? 0x50000 : 0x30000; // GEQUAL / unconditional Z write
        std::array<unsigned,40> setup{};
        make_setup(st,6,setup.data());
        std::array<unsigned,28> prim{};
        prim[1]=1; prim[13]=color; prim[24]=z;
        const int xywh[]{x,y,w,h};
        for (unsigned i=0;i<4;++i) prim[4+i]=std::bit_cast<unsigned>(float(xywh[i]));
        if (triangle) {
            prim[1]=0;
            prim[12]=prim[14]=color;
            prim[6]=std::bit_cast<unsigned>(float(x+w));
            prim[7]=std::bit_cast<unsigned>(float(y));
            prim[8]=std::bit_cast<unsigned>(float(x));
            prim[9]=std::bit_cast<unsigned>(float(y+h));
        }
        const SceneBatch batch{prim.data(),1,setup.data(),1,bank,10,1,zbp,setup[6],
                               true,true,x,y,x+w-1,y+h-1,nullptr,0,0};
        scene_batch(batch,false);
    };
    const auto display = [wide](unsigned bank, std::uint64_t frame) {
        return SceneDisplay{bank,10,1,0,0,640,448,0,false,false,frame,false,!wide};
    };
    const auto picture = [&](unsigned bank, unsigned frame) {return scene_picture(display(bank,frame),wide,true);};
    const auto submit = [&] {
        scene_prepare(nullptr);
        auto enc=wgpuDeviceCreateCommandEncoder(gpu.device,nullptr);
        check(!scene_encode(enc,~0u,nullptr,nullptr),"handoff encode");
        auto commands=wgpuCommandEncoderFinish(enc,nullptr);
        wgpuQueueSubmit(gpu.queue,1,&commands);
        scene_submitted();
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(enc);
    };
    begin();
    draw(bank_a,shared_z,0,0,640,448,bg_a);
    draw(bank_a,shared_z,100,100,80,80,detail_a,0x6000,false,!wide);
    if (!wide) {
        check(picture(bank_a,6).width==width,"missing initial classic triangle scene");
        scene_extent(width,height,640,448,wide);
    }
    draw(bank_b,shared_z,0,0,640,448,bg_b);
    draw(bank_b,shared_z,100,100,80,80,detail_b,0x6000,false,!wide);
    auto a=gpu.buffer(pitch*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    auto b=gpu.buffer(pitch*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
    const auto out_a=picture(bank_a,7);
    check(out_a.width==width && out_a.height==height && std::string_view(out_a.reason)==(wide ? "bank handoff" : "deferred"),
          "bank A disappeared when a different target cleared before scanout");
    scene_seal(a,pitch);
    scene_extent(width,height,640,448,wide);
    submit();
    // A remains independently available; B continues from partial color
    // and depth. Its two late GEQUAL shapes differ only in location.
    draw(bank_b,shared_z,110,110,50,50,0x118822,0x5000,true); // blocked by earlier B draw
    draw(bank_b,shared_z,220,110,50,50,later_b,0x5000,true); // passes B's clear
    check(picture(bank_a,8).width==width,"displayed A lost while B was still drawing");
    scene_extent(width,height,640,448,wide);
    if (!wide) draw(bank_a,shared_z,0,0,640,448,0xd9210f); // uses B's shared Z before its flip
    check(picture(bank_b,9).width==width,"B failed to reach its own scanout");
    scene_seal(b,pitch);
    scene_extent(width,height,640,448,wide);
    if (wide) draw(bank_a,shared_z,0,0,640,448,0xd9210f); // cannot mutate either sealed copy
    submit();
    const auto expect = [&](WGPUBuffer pixels, std::initializer_list<std::array<unsigned,3>> samples,
                            bool uniform = false) {
        WGPUMapAsyncStatus status=WGPUMapAsyncStatus_Aborted;
        auto cb=WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
        cb.mode=WGPUCallbackMode_AllowProcessEvents; cb.userdata1=&status;
        cb.callback=[](WGPUMapAsyncStatus result,WGPUStringView,void *p,void *) {*static_cast<WGPUMapAsyncStatus *>(p)=result;};
        wgpuBufferMapAsync(pixels,WGPUMapMode_Read,0,pitch*height,cb);
        wgpuDevicePoll(gpu.device,true,nullptr); wgpuInstanceProcessEvents(gpu.instance);
        check(status==WGPUMapAsyncStatus_Success,"handoff readback");
        auto words=static_cast<const unsigned *>(wgpuBufferGetConstMappedRange(pixels,0,pitch*height));
        for (auto [x,y,color] : samples) {
            x=wide ? unsigned(width*(0.125+0.75*x/640)) : x*width/640; y=y*height/448;
            check(words[y*pitch/4+x]==color,"sealed color/depth belongs to the wrong generation");
        }
        if (uniform)
            for (unsigned y=0;y<height;++y)
                for (unsigned x=0;x<width;++x)
                    check(words[y*pitch/4+x]==(*samples.begin())[2],"clear did not cover the whole native color target");
        wgpuBufferUnmap(pixels); wgpuBufferRelease(pixels);
    };
    expect(a,{{30,30,bg_a},{130,130,detail_a},{240,130,bg_a}});
    expect(b,{{30,30,bg_b},{130,130,detail_b},{240,130,later_b}});
    if (wide) {
        enum Completion { Continue, ColorWrite, DepthWrite, Resize, Movie };
        for (const auto control : {Continue,ColorWrite,DepthWrite,Resize,Movie}) {
            begin();
            draw(bank_a,shared_z,0,0,640,448,bg_a);
            draw(bank_a,shared_z,100,100,80,80,detail_a,0x6000,false,true);
            check(picture(bank_a,21).width==width,"initial wide A owned");
            scene_extent(width,height,640,448,wide);
            submit();
            // B opens in a fresh working slot, rather than switching from an
            // active A. A is still selected while B receives its first triangles.
            draw(bank_b,shared_z,0,0,640,448,bg_b);
            draw(bank_b,shared_z,100,100,80,80,detail_b,0x6000,false,true);
            check(picture(bank_a,22).width==width,"A should still be displayed");
            const auto seal_a=gpu.buffer(pitch*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
            scene_seal(seal_a,pitch);
            scene_extent(control==Resize ? width+64 : width,height,640,448,wide);
            submit();
            if (control==Resize || control==Movie) {
                auto next=display(bank_b,23); next.movie_observed=control==Movie;
                check(!scene_picture(next,control!=Movie,true).width,"prepared B crossed a resize or movie boundary");
            } else {
                if (control==ColorWrite) scene_writer(bank_b*256u,bank_b*256u+8192u,1);
                if (control==DepthWrite) scene_writer(shared_z*256u,shared_z*256u+8192u,0x3a);
                draw(bank_b,shared_z,105,105,24,24,0x118822,0x5000,true); // B's old Z wins
                draw(bank_b,shared_z,220,110,50,50,later_b,0x5000,true); // new B color
                draw(bank_a,shared_z,0,0,640,448,0x414a9d); // A reused before B's flip
                const auto completed=picture(bank_b,23);
                if (control!=Continue) check(!completed.width,"real RGB/Z writer must revoke B");
                else {
                    check(completed.width==width,"newly initialized B lost after a held A");
                    const auto seal_b=gpu.buffer(pitch*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
                    scene_seal(seal_b,pitch);
                    submit();
                    expect(seal_b,{{30,30,bg_b},{113,113,detail_b},{240,130,later_b}});
                }
            }
            submit();
            expect(seal_a,{{30,30,bg_a},{113,113,detail_a},{240,130,bg_a}});
        }
        enum SeedHandoff { DepthReuse, RealAlias, DirectFlip, ColdClear };
        for (const auto mode : {DepthReuse,RealAlias,DirectFlip,ColdClear}) {
            begin();
            if (mode!=ColdClear) {
                draw(bank_a,shared_z,0,0,640,448,bg_a);
                draw(bank_a,shared_z,100,100,80,80,detail_a); // sprite-only previous source
                check(picture(bank_a,31).width==width,"initial wide sprite A owned");
                scene_extent(width,height,640,448,wide);
                submit();
            }
            draw(bank_b,shared_z,0,0,640,448,bg_b);
            if (mode!=ColdClear) {
                check(picture(bank_a,32).width==width,"A lost before clear-only B's flip");
                scene_extent(width,height,640,448,wide);
                submit();
            }
            if (mode==DepthReuse || mode==RealAlias)
                draw(bank_a,mode==RealAlias ? bank_b : shared_z,0,0,640,448,bg_a);
            const auto result=picture(bank_b,33);
            const bool owned=mode==DepthReuse || mode==DirectFlip;
            check(bool(result.width)==owned,"clear-only bank must require proof and survive only disjoint depth reuse");
            if (owned) {
                const auto seal=gpu.buffer(pitch*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
                scene_seal(seal,pitch);
                submit();
                expect(seal,{{0,0,bg_b}},true);
            } else submit();
        }
    }
    if (wide) for (unsigned control=0;control<4;++control) {
        begin();
        draw(bank_b,shared_z,0,0,640,448,bg_b);
        draw(bank_b,shared_z,100,100,80,80,detail_b,0x6000);
        draw(bank_a,shared_z,0,0,640,448,bg_a);
        const bool direct=control==3;
        const native_ui_bridge::Target target{direct ? bank_b : bank_a,10,0,0,639,control==2 ? 448u : 447u,1};
        // The same raw rectangle can claim B's pages while addressing A.
        // Only the ordinary GS scissor decides whether it can write B.
        const at1::native_ui::Canvas ink{520,direct ? 0 : control==0 ? 448 : 446,96,40,
            std::vector<std::uint32_t>(96*40,0x80ffffff)};
        (void)scene_canvas(target,ink,0);
        const auto b_pic=picture(bank_b,19);
        check(bool(b_pic.width)==(control<2),"retained B must survive only the disjoint clipped canvas");
        if (b_pic.width) {
            const auto seal=gpu.buffer(pitch*height,WGPUBufferUsage_CopyDst|WGPUBufferUsage_MapRead);
            scene_seal(seal,pitch);
            submit();
            expect(seal,{{30,30,bg_b},{130,130,detail_b},{550,4,bg_b}});
        } else submit();
    }
    for (unsigned control=0;control<(wide ? 5u : 7u);++control) {
        begin();
        draw(bank_a,shared_z,0,0,640,448,bg_a);
        if (control!=2) draw(bank_a,shared_z,100,100,80,80,detail_a,0x6000,false,!wide);
        if (!wide) {
            picture(control==2 ? bank_b : bank_a,9);
            if (control!=1) scene_extent(width,height,640,448,wide);
        }
        draw(bank_b,control==1 ? bank_a : shared_z,0,0,640,448,bg_b);
        if (control==0) scene_writer(0,8192); // color write to staged A before scanout
        if (control==3) scene_reset();
        auto source=display(bank_a,control==5 ? 11 : 10);
        source.movie_observed=control==4;
        source.overlay=control==6;
        check(!scene_picture(source,wide && control!=4,true).width,
              "invalidating writer, reset or unsupported source resurrected staged bank A");
        submit();
    }
    check(!gpu.errors,"handoff GPU validation error");
    std::cout << "ordered " << (wide ? "wide" : "classic triangle") << " bank handoff: sealed A/B RGBA, held B depth and refusal controls\n";
}

int portrait_main() {
    Device gpu;
    ps2::gs::build_tables();
    std::vector<unsigned> tables;
    ps2::gs::swizzle_tables(tables);
    for (unsigned y=0;y<128;++y) for (unsigned x=0;x<128;++x)
        ps2::gs::g_memory[0x2fc000+y/64*8192+ps2::gs::g_off8[y%64][x]]=(13*x+7*y)&255;
    std::array<unsigned,512> clut{};
    for (unsigned i=0;i<256;++i) clut[i]=0x80000000u|((17*i&255)<<16)|((5*i&255)<<8)|(3*i&255);
    std::array<WGPUBindGroupLayoutEntry,8> entries;
    for (unsigned i=0;i<entries.size();++i) {
        auto &e=entries[i]; e=WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
        e.binding=i; e.visibility=WGPUShaderStage_Compute;
        e.buffer.type=i==2?WGPUBufferBindingType_Uniform:(i==1||i==3||i==6)?WGPUBufferBindingType_ReadOnlyStorage:WGPUBufferBindingType_Storage;
    }
    auto desc=WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
    desc.entries=entries.data(); desc.entryCount=entries.size();
    Context ctx{gpu.device,gpu.queue,gpu.upload(ps2::gs::g_memory,sizeof ps2::gs::g_memory),gpu.upload(tables.data(),tables.size()*4),
        gpu.upload(clut.data(),sizeof clut),wgpuDeviceCreateBindGroupLayout(gpu.device,&desc),1,kFixtureGsShader};
    check(scene_init(ctx),"scene init");
    bank_handoff(gpu,true);
    bank_handoff(gpu,false);
    enabled.store(true);
    constexpr auto left=Family::portrait_left,right=Family::portrait_right;
    const auto wide=portrait_run(gpu,Plain,true,left,1365,0);
    const auto shifted=portrait_run(gpu,Commit,true,left,1365,1);
    check(wide!=shifted,"committed X did not reach pixels");
    check(wide==portrait_run(gpu,Replay,true,left,1365,1),"replayed invocation shifted");
    for (const auto &[mode,id] : {std::pair{EarlyPrepare,2}, {OwnerLoss,3}, {DisplayLoss,4}, {Reset,5}, {Missing,6}, {Reordered,7}, {Rewrite,8}, {BrokenHandle,9}})
        check(wide==portrait_run(gpu,mode,true,left,1365,id),"refusal changed wide RGB");
    portrait_run(gpu,Cull,true,left,1365,10);
    const auto classic=portrait_run(gpu,Plain,false,left,1023,0);
    check(classic==portrait_run(gpu,Commit,false,left,1023,11),"4:3 color/geometry mismatch");
    // At this raster density a logical 80 is exactly 160 physical samples.
    // Compare all portrait/stone lanes to the canonical render at their
    // translated positions, including the indexed palette phase and blend.
    constexpr unsigned w=1280;
    const auto stock=portrait_run(gpu,Plain,true,right,w,0);
    const auto moved=portrait_run(gpu,Commit,true,right,w,12);
    unsigned compared=0, filter_ties=0;
    for(unsigned y=100;y<300;++y) for(unsigned x=100;x<750;++x) {
        const auto a=stock[y*w+x], b=moved[y*w+x+160];
        if (a!=b) {
            // The shifted hardware interpolator can round a bilinear channel
            // tie differently. Indexed cells, alpha and background stay exact.
            check(y>=190 && (a>>24)==(b>>24) && a!=0x009f4c1e && b!=0x009f4c1e,"unexpected translated coverage or palette phase");
            for (unsigned c=0;c<24;c+=8)
                check(std::abs(int((a>>c)&255)-int((b>>c)&255))<=1,"translated source-over color changed");
            ++filter_ties;
        }
        compared+=a!=0x009f4c1e;
    }
    check(compared>1000 && filter_ties<compared/100 && stock!=moved && !gpu.errors,"offscreen observation missing or GPU validation error");
    check(wide==portrait_run(gpu,ScaleDisplayLoss,true,left,1365,13),"changed display moved the old wide seal");
    check(wide==portrait_run(gpu,ScaleReset,true,left,1365,14),"HUD reset moved the old wide seal");
    portrait_run(gpu,RetainedRevoked,true,left,1365,15);
    portrait_run(gpu,RetainedReused,true,left,1365,16);
    const bool scale_ok=shifted==portrait_run(gpu,Scale,true,left,1365,17);
    const bool retained_ok=shifted==portrait_run(gpu,Retained,true,left,1365,18);
    if (!scale_ok) std::cerr << "scale change: old-generation RGBA lost the shift\n";
    if (!retained_ok) std::cerr << "retained bank: selected RGBA lost the shift\n";
    check(scale_ok && retained_ok && !gpu.errors,"extent handoff portrait RGBA");
    check(shifted==portrait_run(gpu,RetainedSealed,true,left,1365,19) && !gpu.errors,
          "retained wide seal lost the shift across next 4:3 extent");
    std::cout << "11/11 atomically at prepare; 0/11 early prepare, owner/display/reset/missing/order/replay/cull/rewrite/bad handle; 4:3 RGBA identical\n";
    std::cout << "old-scale seal and retained bank preserve shifted RGBA; display/reset/revoked/reused preserve original\n";
    return 0;
}
} // namespace
} // namespace ps2::gs::gpu::hw

int main() try { return ps2::gs::gpu::hw::portrait_main(); }
catch (const std::exception &e) { std::cerr << e.what() << '\n'; return 2; }
