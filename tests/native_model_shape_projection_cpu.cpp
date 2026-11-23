#include "at1/native_model_shape.hpp"

#include <iostream>
#include <iterator>
#include <limits>
#include <string_view>
#include <vector>

namespace model = at1::native_model;
namespace author = at1::effect_author;

int main(int argc, char **argv) {
    // Private originals and projected vertices travel only through pipes.
    const std::vector<std::uint8_t> source{std::istreambuf_iterator<char>(std::cin), {}};
    model::LocalToClip local_to_clip{{
        {0.125f,0,0,0.125f}, {0,-0.125f,0,-0.25f},
        {0,0,0.0625f,0.25f}, {0.03125f,0,0.125f,1}
    }};
    unsigned bank = 4;
    if (argc == 2) {
        const std::string_view invalid = argv[1];
        if (invalid == "bad-matrix")
            local_to_clip[3][3] = std::numeric_limits<float>::infinity();
        else if (invalid == "overflow")
            local_to_clip[0][0] = std::numeric_limits<float>::max();
        else if (invalid == "zero-clip")
            local_to_clip = {};
        else if (invalid.size()==1 && invalid[0]>='0' && invalid[0]<='9')
            bank = static_cast<unsigned>(invalid[0]-'0');
        else
            return 4;
    }
    const auto bound = model::build_untextured_shape_draw(source,bank,local_to_clip,2,17,41);
    if (!bound)
        return 2;
    const auto &draw = bound->draw;
    const auto *neutral = std::get_if<author::Image::Rgba>(&bound->neutral_image.pixels);
    if (!draw.geometry || draw.first!=0 || draw.count!=draw.geometry->indices.size() ||
        draw.count!=draw.geometry->vertices.size() || draw.target!=2 || draw.image!=17 ||
        draw.scissor || !draw.material.valid() || !draw.material.depth_write ||
        draw.material.blend!=author::Material::Blend::source_over || draw.material.alpha!=author::Material::AlphaTest{} ||
        bound->neutral_image.ordinal!=draw.image || bound->neutral_image.generation!=41 ||
        bound->neutral_image.linear || bound->neutral_image.sampling!=author::Image::Sampling::premultiplied ||
        !neutral || !*neutral || (*neutral)->width!=1 || (*neutral)->height!=1 ||
        (*neutral)->pixels.size()!=1)
        return 3;
    if ((*neutral)->pixels.front()!=at1::hse_source::Pixel{255,255,255,255})
        return 3;
    std::cout.write(reinterpret_cast<const char *>(draw.material.tint.data()), 4*sizeof(float));
    for (std::uint32_t k=0; k<draw.count; ++k) {
        if (draw.geometry->indices[k]!=k)
            return 3;
        const auto &v=draw.geometry->vertices[k];
        const float components[]{v.clip[0],v.clip[1],v.clip[2],v.clip[3],v.uv[0],v.uv[1],
                                 v.color[0],v.color[1],v.color[2],v.color[3]};
        std::cout.write(reinterpret_cast<const char *>(components), sizeof(components));
    }
    return std::cout ? 0 : 5;
}
