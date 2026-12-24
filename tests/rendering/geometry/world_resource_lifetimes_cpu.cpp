#include "at1_scene_source.hpp"
#include "at1_geometry.hpp"
#include <cassert>

namespace {
using namespace ps2;
struct Model { unsigned value{}; };
struct Overlay { unsigned value{}; };

template<class T>
std::shared_ptr<const T> resolve(at1_geometry::WorldResources &resources,unsigned address,
                                  std::span<const std::uint8_t> input,unsigned context) {
    return resources.get_object<T>(address,unsigned(input.size()),[&]{return input;},
        [context](T &out,auto bytes) {
            out.value=context+unsigned(bytes.size())+bytes.front()+bytes.back();
            return true;
        },context);
}
}

int main() {
    using namespace ps2;
    at1_geometry::WorldResources resources;
    constexpr unsigned page=1u<<scene_source::world_page_shift,source=32*page-8;
    std::array<std::uint8_t,32> data{};
    data.front()=1;data.back()=3;
    auto model=resolve<Model>(resources,source,data,3);
    auto alt=resolve<Model>(resources,source,data,4);
    auto overlay=resolve<Overlay>(resources,source,data,3);
    const auto lifetime=resources.lifetime(source);
    assert(model->value==39 && alt->value==40 && overlay->value==39 && lifetime);
    assert(resolve<Model>(resources,source|0xa0000000u,data,3)==model);
    assert(resolve<Model>(resources,source,data,4)==alt);
    assert(resolve<Overlay>(resources,source,data,3)==overlay);
    auto attachment=resources.get_attachment<unsigned>(source,7).first;
    assert(attachment && resources.get_attachment<unsigned>(source,8).first!=attachment);

    // Every shape is looked up again after other addresses have reused hot slots.
    std::vector<std::shared_ptr<const Model>> shapes;
    constexpr unsigned start=64*page;
    for(unsigned i=0;i<2048;++i)
        shapes.push_back(resolve<Model>(resources,start+i*16,std::span(data).first(8),i));
    for(unsigned i=0;i<2048;++i)
        assert(resolve<Model>(resources,start+i*16,std::span(data).first(8),i)==shapes[i]);
    assert(resolve<Model>(resources,source,data,3)==model);
    data.back()=9;
    resources.written((source+31)|0x20000000u,1);
    auto updated=resolve<Model>(resources,source,data,3);
    assert(updated!=model && model->value==39 && updated->value==45);
    assert(resolve<Overlay>(resources,source,data,3)->value==45);
    assert(resolve<Model>(resources,source,data,4)->value==46);
    resources.release(source+31,1);
    assert(!resources.lifetime(source) && !resources.get_attachment<unsigned>(source,7).first);
    assert(resources.lifetime(start) && resolve<Model>(resources,start,std::span(data).first(8),0)==shapes[0]);
    assert(resolve<Model>(resources,source,data,3)!=updated && resources.lifetime(source)!=lifetime);
    assert(resources.get_attachment<unsigned>(source,7).first!=attachment);

    // Narrowing the last observed view releases continuation pages but keeps
    // the same allocation; growing it must observe writes on those pages again.
    auto small=resolve<Model>(resources,source,std::span(data).first(8),3);
    const auto narrow_life=resources.lifetime(source);
    resources.release(source+31,1);
    assert(resources.lifetime(source)==narrow_life && small->value==12);
    auto large=resolve<Model>(resources,source,data,3);
    assert(large->value==45 && resources.lifetime(source)==narrow_life);
    data.back()=11;
    resources.written(source+31,1);
    assert(resolve<Model>(resources,source,data,3)->value==47);
    std::weak_ptr<const unsigned> weak=resources.get_attachment<unsigned>(source,7).first;
    ++at1_geometry::world_epoch;
    assert(!resources.get_attachment<unsigned>(source,7).first && weak.expired());
    assert(!resources.lifetime(source) && !resources.lifetime(start));
    assert(resolve<Model>(resources,source,data,3)->value==47 && resources.lifetime(source)!=narrow_life);
    assert(model->value==39 && *attachment==0);
}
