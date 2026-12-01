#include "at1_surface_source.hpp"
#include <cassert>
int main() {
 using namespace ps2;namespace r=at1::surface_resources;namespace d=at1::display_resources;
 auto first=r::create(0x4553530000ull,1,{256,256,d::ColorFormat::rgba5551,d::DepthFormat::unsigned32});
 at1_surface_source::select_texture(first);
 screen_source::Draw draw;at1_surface_source::texture(draw,~0ull);
 assert(draw.texture.surface==first->color.value && draw.surface_lease==first);
 assert(draw.texture.tex0==scene_source::material_texture_fields);
 auto state=at1_surface_source::snapshot();auto resources=r::snapshot();
 scene_source::world_epoch=2;bool stale=false;
 try {at1_surface_source::texture(draw,0);}catch(const std::runtime_error&){stale=true;}
 assert(stale);r::restore(resources,2);at1_surface_source::restore(state);
 screen_source::Draw restored;at1_surface_source::texture(restored,0);
 assert(restored.texture.surface==first->color.value && restored.surface_lease!=first);
 r::reset();at1_surface_source::clear();assert(draw.surface_lease==first);
 bool absent=false;try {at1_surface_source::restore(state);}catch(const std::invalid_argument&){absent=true;}assert(absent);
 auto display=at1_display_source::owner.initialize(11,2,{640,448,d::ColorFormat::rgb8,d::DepthFormat::unsigned16},{640,448,false,false});
 at1_surface_source::select_texture(display->colors[1].value,display);state=at1_surface_source::snapshot();
 at1_surface_source::clear();at1_surface_source::restore(state);scene_source::WorldMaterial material;
 at1_surface_source::material(material,~0ull,1);
 assert(material.surface_source==display->colors[1].value && material.surface_lease==display);
 assert(material.values.contexts[1].replaces_image && material.values.contexts[1].texture_value==scene_source::material_texture_fields);
 at1_surface_source::clear();assert(!at1_surface_source::snapshot().surface);
}
