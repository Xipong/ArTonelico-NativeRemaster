from pathlib import Path
p=Path("tests/rendering/materials/native_pc_materials_pixels.inc")
s=p.read_text()
a=s.index("void map_ordered_feedback()")
b=s.index("\nvoid overlapping_coverage_pixels()",a)
t=s[a:b]
t=t.replace('for (const unsigned format:{PSMCT24,PSMCT32}) for (const unsigned zfmt:{PSMZ16,PSMZ16S}) {',
'''for (const bool paletted:{false,true})
    for (const unsigned format:{PSMCT24,PSMCT32}) for (const unsigned zfmt:{PSMZ16,PSMZ16S}) {''')
t=t.replace('            auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);',
'''            if (paletted) {
                constexpr auto image=at1_tim2_transfer::kNativeSourceBit|0x50434d4157ull;
                constexpr auto palette=image+1;
                // The ordinary PSMT4 texture path must shade the same alpha
                // values. Index 7 modulates each model channel by 128/128.
                constexpr std::array<std::uint8_t,4> indices{0x77,0x77,0x77,0x77};
                constexpr auto entries=[] {
                    std::array<unsigned,16> values{};
                    values[7]=0x80808080u;
                    return values;
                }();
                gpu::publish_image({{image,0,0},4,2,PSMT4,indices});
                gpu::publish_image({{palette,0,0},16,1,PSMCT32,
                    {reinterpret_cast<const std::uint8_t *>(entries.data()),sizeof entries}});
                item.source.prim|=16u;
                item.source.image_source={image,0,0};
                item.source.palette_source={{palette,0,0},0,16,0,0,scene_source::PaletteSource::Order::linear};
                item.state.prim=item.source.prim;
                auto &ctx=item.state.ctx[0];
                ctx.tex0=(1ull<<14)|(std::uint64_t(PSMT4)<<20)|(2ull<<26)|(1ull<<30)|(1ull<<34);
                ctx.clamp=1u|(1u<<2);
            }
            auto geometry=std::make_shared<scene_source::WorldGeometry>(*item.source.geometry);''')
t=t.replace('<<" z="<<zfmt<<" interlock="<<requested', '<<" z="<<zfmt<<" psmt4="<<paletted<<" interlock="<<requested')
assert t!=s[a:b]
p.write_text(s[:a]+t+s[b:])
