// Bounded AOT witnesses have private RAM and no TKTE bus. Keep the fixture's
// own bounds and MMIO checks on every slot, independently of the fast path.
// Include in the fixture namespace after Cpu, ld64 and st64.
template<unsigned... Registers>
void load_gprs64(Cpu &c, unsigned base, int offset) {
    for (unsigned r : {Registers...}) {
        c.r[r].d[0] = ld64(c.r[base].w[0] + offset);
        offset += 8;
    }
}

template<unsigned... Registers>
void store_gprs64(Cpu &c, unsigned base, int offset) {
    for (unsigned r : {Registers...}) {
        st64(c.r[base].w[0] + offset, c.r[r].d[0]);
        offset += 8;
    }
}
