
int mapped_rows=0,validity_gate=1;unsigned fixture_operand=0;std::vector<int> stages;
void range_native(Cpu&,unsigned,unsigned);void tail_native(Cpu&,unsigned,unsigned);void geometry_native(Cpu&,unsigned,unsigned);void primitive_native(Cpu&,unsigned,unsigned);void geometry_return(Cpu&,unsigned,unsigned);
void clamp_native(Cpu&,unsigned,unsigned);void recipe_native(Cpu&,unsigned,unsigned);void count_native(Cpu&,unsigned,unsigned);void status_native(Cpu&,unsigned,unsigned);
void unit_0005(Cpu &c,unsigned e,unsigned d) {
 if(e==139) {c.pc=c.r[31].w[0];return;} // base text/icon renderer boundary
 if(e==148) {if(ld16(c.r[5].w[0]+12)==25) {geometry_native(c,0,d);return;}c.pc=c.r[31].w[0];return;}
 if(e==136) {tail_native(c,0,d);return;} // native tail includes current highlight
 if(e==144) {c.pc=c.r[31].w[0];return;} // renderer state restoration boundary
 throw std::runtime_error("unexpected draw dependency "+std::to_string(e));
}
void unit_0006(Cpu &c,unsigned e,unsigned d) {if(e!=73&&e!=76) throw std::runtime_error("geometry continuation");geometry_return(c,e,d);}
void unit_0008(Cpu &c,unsigned e,unsigned d) {if(e==269) {primitive_native(c,0,d);return;}if(e==270) {c.pc=c.r[31].w[0];return;}throw std::runtime_error("GS boundary");}
void unit_0007(Cpu &c,unsigned e,unsigned d) {
 if(e==157) {clamp_native(c,0,d);return;}
 if(e==39) {c.pc=c.r[31].w[0];return;} // original sprite visibility operation: no geometry change
 if(e==98) {check(c.r[5].w[0]==L+2304+(mapped_rows+ld32(G+2144))*4*8,"original scrolled customization pointer");++mapped_rows;c.pc=c.r[31].w[0];return;}
 throw std::runtime_error("selector/render dependency");
}
void unit_0010(Cpu &c,unsigned e,unsigned) {if(e==209||e==211) {c.pc=c.r[31].w[0];return;}throw std::runtime_error("scrollbar draw boundary");}
void unit_0011(Cpu &c,unsigned e,unsigned) {if(e!=309) throw std::runtime_error("sound boundary");c.pc=c.r[31].w[0];}
