// Included by the actual source-owned resource renderer fixture.
// The oracle is the GS integer attachment rule, independent of passes and caches.
void pabe_material_pixels() {
    reset();
    const auto base_state=material;
    struct Expected {U at,color;};
    std::vector<Expected> expected;
    unsigned scenario=0;
    const auto issue=[&](U source,U format,U mask,unsigned reverse,U fix,bool date,unsigned datm) {
        const unsigned x=2*(scenario%32),y=scenario/32;
        constexpr U seed=0x59318254u;
        material=base_state;vertices(seed,x,y,2,1,false);
        State state=base_state;
        state.prim=6u|0x40u;state.prmodecont=state.colclamp=state.pabe=1;
        auto &context=state.ctx[0];
        context.frame=(10ull<<16)|(std::uint64_t(format)<<24)|(std::uint64_t(mask)<<32);
        context.zbuf=1ull<<32;
        context.alpha=(reverse?0x62u:0x68u)|(std::uint64_t(fix)<<32);
        context.test=date ? (1ull<<14)|(std::uint64_t(datm)<<15) : 0;
        context.scissor=(63ull<<16)|(31ull<<48);
        std::array<Vertex,2> vertices{};
        for(auto &v:vertices) {
            v.r=source;v.g=source>>8;v.b=source>>16;v.a=source>>24;v.q=1;
        }
        vertices[0].x=x*16;vertices[1].x=(x+2)*16;
        vertices[0].y=y*16;vertices[1].y=(y+1)*16;
        ++g_setup_generation;
        draw(state,vertices.data(),vertices.size());
        U result=source&0xff000000u;
        for(unsigned shift=0;shift<24;shift+=8) {
            const int cs=(source>>shift)&255,cd=(seed>>shift)&255;
            // PABE's gate tests source alpha bit seven before blending.
            const int product=(reverse?-cs:cs)*int(fix);
            const int quotient=product>=0?product/128:-((-product+127)/128);
            const int value=(source&0x80000000u)?std::clamp(cd+quotient,0,255):cs;
            result|=U(value)<<shift;
        }
        const U protected_bits=mask|(format==PSMCT24?0xff000000u:0);
        result=(result&~protected_bits)|(seed&protected_bits);
        if(date&&(format==PSMCT24||unsigned((seed>>31)&1u)!=datm))result=seed;
        const U address=y*width+x;
        expected.push_back({address,result});++scenario;
    };
    for(const U format:{U(PSMCT32),U(PSMCT24)})for(unsigned reverse:{0u,1u})
    for(U fix:{0u,64u,129u})for(U mask:{0u,0xff00ff00u})for(U alpha:{0u,127u,128u,255u})
        issue((alpha<<24)|0x006582c9u,format,mask,reverse,fix,false,0);
    for(const U format:{U(PSMCT32),U(PSMCT24)})for(unsigned datm:{0u,1u})
        issue(0xff6582c9u,format,0,0,64,true,datm);
    const auto actual=pixels();
    for(const auto &sample:expected)
        equal(actual[sample.at],sample.color,"PABE/FIX/DATE attachment pixels differ from integer truth table");
    std::printf("PABE: %u ordered source-alpha/FIX/mask/DATE pixel cases PASS\n",scenario);
}
