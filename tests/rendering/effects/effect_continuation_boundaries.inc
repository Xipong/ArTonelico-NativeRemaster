// Inside namespace gen of the private sliced AOT harness.
static constexpr unsigned arena_head=0x008be360, heap_node=0x19000;
static bool heap_live;
static bool fixture_staged, fixture_skip_projector, fixture_yield_projected;
static std::uint64_t fixture_trace_frame;
static ::at1::effect_recipe::ProjectionBatch fixture_projection;
static ps2::at1_effect_graph_cut::detail::WriterCounts fixture_projection_proof;
static unsigned heap_allocations, heap_releases;
void unit_0003(Cpu&, unsigned, unsigned);
void unit_008B(Cpu&, unsigned, unsigned);
void unit_00B5(Cpu& c, unsigned, unsigned) {
    std::fprintf(stderr,"allocator diagnostic message=%08x a1=%x v0=%x cursor=%u tail=%08x count=%u at %08x\n",
        c.r[4].w[0],c.r[5].w[0],c.r[2].w[0],ld32(c.r[28].w[0]-17204),
        ld32(arena_head+16),ld16(0xacd010+2*(target>>5)),c.r[31].w[0]);
    std::abort();
}

// Bound the EE heap primitive, not the VRAM allocator. The real caller must
// link/unlink the returned node and update the page tables and high water.
static bool heap_node_boundary(Cpu &c, unsigned entry) {
    if (entry==88) {
        assert(!heap_live && c.r[4].d[0]==1 && c.r[5].d[0]==16);
        heap_live=true;
        ++heap_allocations;
        set32(c.r[2],heap_node);
    } else if (entry==73) {
        assert(heap_live && c.r[4].d[0]==heap_node);
        heap_live=false;
        ++heap_releases;
    } else {
        return false;
    }
    c.pc=c.r[31].w[0];
    return true;
}
