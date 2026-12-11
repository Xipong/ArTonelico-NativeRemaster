void check_dynamic_blend() {
    using namespace hip_pose;
    constexpr unsigned owner=0x1700000,stream=owner+0x100,clips=owner+0x1000;
    constexpr unsigned palette=owner+0x2000,outputs=owner+0x3000,count=5;
    const auto observer=scene_source::world_write_observer.exchange(at1_geometry::world_resource_written);
    account_dynamic_controls=true;
    for(unsigned type:{0u,1u,3u})for(unsigned mode:{0u,1u,2u})for(bool interrupts:{false,true}) {
        at1_geometry::world_resources.clear();
        std::memset(g_ram+owner,0,0x4000);
        store(owner+12,stream);store(owner+4,palette);store(owner+16,clips);
        st16(stream+8,type);st16(stream+10,mode);store(stream+12,count);
        store(clips+12,2u);store(palette+12,4u);
        for(unsigned i=0;i<2;++i) {
            store(clips+28+144*i,19u*(i+1));
            store(clips+32+144*i,Matrix{{{1.25f+i,.125f,.25f,0},{.5f,.75f+i,.125f,0},
                                       {.125f,.25f,1.5f+i,0},{2.f+i,-3.f-i,4.f+i,1}}});
        }
        for(unsigned i=0;i<4;++i)
            store(palette+16+64*i,Matrix{{{1.f+i,.25f,-.5f,0},{.125f,1.2f+i,.25f,0},
                                          {-.375f,.125f,.75f+i,0},{2.f*i,-1.f-i,3.f-i,1}}});
        for(unsigned i=0;i<count;++i) {
            const auto row=stream+16+80*i;
            store(row,Vector{.1f+i,-.3f-i,.8f+i,1});store(row+12,outputs+32*i);
            store(row+16,Vector{.6f-i,.2f+i,-.4f,0});store(row+28,outputs+32*i+16);
            store(row+32,i%2 ? Vector{1,.25f,.5f,.75f} : Vector{.125f,.25f,.375f,.25f});
            for(unsigned j=0;j<4;++j)store(row+48+4*j,(j+i)%4);
            store(row+64,std::array{19u,19u,38u,777u,~0u}[i]);
        }
        const auto reset_outputs=[&] {
            for(unsigned i=0;i<2*count;++i)store(outputs+16*i,Vector{91,92,93,94});
        };
        reset_outputs();
        auto original=call_pose(owner);
        dynamic_interrupts=interrupts;
        original_dynamic_blend::run(original);
        const auto expected=read<std::array<Vector,2*count>>(outputs);
        for(bool suspend:{false,true}) {
            reset_outputs();
            auto candidate=call_pose(owner);
            dynamic_interrupts=interrupts;
            suspend_dynamic=suspend;
            if(suspend)candidate.budget=0;
            const auto initial_budget=candidate.budget;
            native_dynamic_blend::run(candidate);
            unsigned resumes=0;
            while(candidate.pc==(0x33cac0u|kUnwind)) {
                check(suspend && ++resumes<count,"dynamic Blend yields once between rows");
                state::Writer checkpoint;
                dynamic_blend::state(checkpoint);
                const auto saved=dynamic_blend::active;
                state::Reader truncated(checkpoint.out.data(),checkpoint.out.size()-1);
                bool refused=false;
                try {dynamic_blend::state(truncated);}catch(const std::runtime_error&){refused=true;}
                check(refused && dynamic_blend::active.size()==saved.size() &&
                      dynamic_blend::active.at(1).basis==saved.at(1).basis,
                      "truncated Blend checkpoint preserves its live basis");
                dynamic_blend::active.clear();
                state::Reader restore(checkpoint.out.data(),checkpoint.out.size());
                dynamic_blend::state(restore);
                native_dynamic_blend::run(candidate,0x33cac0);
            }
            suspend_dynamic=false;
            const auto result=read<std::array<Vector,2*count>>(outputs);
            if(result!=expected) {
                for(unsigned i=0;i<result.size();++i)if(result[i]!=expected[i])
                    std::cerr<<"Blend type="<<type<<" mode="<<mode<<" row="<<i<<" actual="
                             <<result[i][0]<<','<<result[i][1]<<','<<result[i][2]<<" expected="
                             <<expected[i][0]<<','<<expected[i][1]<<','<<expected[i][2]<<'\n';
            }
            check(std::memcmp(result.data(),expected.data(),sizeof(expected))==0,
                  "native dynamic Blend positions and normals match retail bits");
            check(candidate.pc==original.pc && candidate.r[29].w[0]==original.r[29].w[0] &&
                  candidate.r[2].d[0]==original.r[2].d[0] && candidate.fcr31==original.fcr31,
                  "dynamic Blend preserves return, stack, status and comparison");
            if(initial_budget-candidate.budget!=10000000-original.budget)
                std::cerr<<"Blend cycles type="<<type<<" mode="<<mode<<" irq="<<interrupts
                         <<" native="<<(initial_budget-candidate.budget)<<" old="<<(10000000-original.budget)<<'\n';
            check(initial_budget-candidate.budget==10000000-original.budget,
                  "dynamic Blend preserves virtual source credits");
            check(dynamic_blend::active.empty() && dynamic_interrupts==interrupts,
                  "dynamic Blend completes its owner and interrupt state");
        }
    }
    struct BlendResultWatch {};
    const auto observed=at1_geometry::world_resources.watch_input<BlendResultWatch>(outputs,32*count);
    const auto before=observed->value;
    auto repeat=call_pose(owner);dynamic_interrupts=false;
    native_dynamic_blend::run(repeat);
    check(observed->value==before,"unchanged dynamic outputs do not invalidate geometry or GPU uploads");
    store(stream+16,Vector{30,40,50,1});store(stream+28,outputs);
    repeat=call_pose(owner);native_dynamic_blend::run(repeat);
    check(observed->value!=before,"changed dynamic output invalidates its geometry consumer");
    constexpr unsigned destination=owner+0x4000,inverse=destination+128;
    store(inverse,identity);
    update_blend_matrix(destination,clips,0,inverse);
    const auto initial=read<Matrix>(destination);
    const auto result_watch=at1_geometry::world_resources.watch_input<BlendResultWatch>(destination,sizeof(Matrix));
    auto unchanged=result_watch->value;
    update_blend_matrix(destination,clips,0,inverse);
    check(result_watch->value==unchanged && read<Matrix>(destination)==initial,
          "unchanged palette dependencies retain the original output");
    auto bind=identity;bind[3][0]=7;store(inverse,bind);
    update_blend_matrix(destination,clips,0,inverse);
    check(read<Matrix>(destination)==clip_product(clip_transforms(clips)->at(0).world,bind),
          "inverse bind changes invalidate the palette product");
    store(destination,Matrix{});
    update_blend_matrix(destination,clips,0,inverse);
    check(read<Matrix>(destination)==clip_product(clip_transforms(clips)->at(0).world,bind),
          "another output author invalidates the palette product");
    // Aliased bind/output must consume the new matrix on every invocation.
    store(destination,identity);
    for(unsigned i=0;i<2;++i) {
        const auto expected=clip_product(clip_transforms(clips)->at(0).world,read<Matrix>(destination));
        update_blend_matrix(destination,clips,0,destination);
        check(read<Matrix>(destination)==expected,"aliased bind/output does not reuse an old product");
    }
    at1_geometry::world_resources.release(inverse,sizeof(Matrix));
    store(inverse,identity);
    update_blend_matrix(destination,clips,0,inverse);
    check(read<Matrix>(destination)==clip_transforms(clips)->at(0).world,
          "retired inverse allocation cannot preserve the old palette dependency");
    account_dynamic_controls=false;
    scene_source::world_write_observer.store(observer);
}

// CPU source benchmark; no claim about GPU timings or campaign frame rate.
void benchmark_dynamic_blend() {
    using namespace hip_pose;
    check_dynamic_blend();
    constexpr unsigned owner=0x1700000,stream=owner+0x100;
    st16(stream+8,0);st16(stream+10,1);
    scene_source::world_write_observer.store(at1_geometry::world_resource_written);
    account_dynamic_controls=true;dynamic_interrupts=false;
    constexpr unsigned invocations=20000;
    const auto measure=[&](auto invoke) {
        const auto start=std::chrono::steady_clock::now();
        for(unsigned n=0;n<invocations;++n) {auto c=call_pose(owner);invoke(c);}
        return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    };
    const auto original=[](Cpu &c){original_dynamic_blend::run(c);};
    const auto native=[](Cpu &c){native_dynamic_blend::run(c);};
    measure(original);measure(native);
    for(unsigned round=0;round<3;++round) {
        const auto old_ms=measure(original),new_ms=measure(native);
        std::cout<<"Dynamic Blend "<<invocations<<" identical five-row invocations: original_ms="
                 <<old_ms<<" native_ms="<<new_ms<<" ratio="<<old_ms/new_ms<<'\n';
    }
}
