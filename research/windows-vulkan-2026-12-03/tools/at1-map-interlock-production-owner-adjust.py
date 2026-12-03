from pathlib import Path
p=Path("tests/rendering/materials/native_pc_materials_pixels.inc")
s=p.read_text()
a=s.index("void check_map_feedback_target_changes(")
b=s.index("\nvoid map_ordered_feedback()",a)
t=s[a:b]
t=t.replace('    constexpr unsigned color=0x800e519au;','''    constexpr unsigned color=0xc10e519au;
    const auto blend=[=](unsigned destination) {
        unsigned rgba=color&0xff000000u;
        for (const unsigned shift:{0u,8u,16u}) {
            const int src=(color>>shift)&255u,dst=(destination>>shift)&255u;
            rgba|=unsigned(std::clamp(dst+(((src-dst)*int(color>>24))>>7),0,255))<<shift;
        }
        return rgba;
    };''')
t='\n'.join(line for line in t.split('\n') if 'fork pixel' not in line)
t=t.replace('need(current.color[at]==color &&', 'need(current.color[at]==blend(original.color[at]) &&')
t=t.replace('    const auto new_depth=next_triangle(300);\n    need(new_depth.color[at]==color &&', '''    const auto seed=read(at1HalBeginEncoding(g_device,nullptr),SC.gen->color,
        SC.gen->depth,width,height,SC.gen->depth_owner->integer);
    const auto new_depth=next_triangle(300);
    need(new_depth.color[at]==blend(seed.color[at]) &&''')
p.write_text(s[:a]+t+s[b:])
