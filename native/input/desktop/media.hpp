#pragma once
#include "coordinator.hpp"

namespace ps2::at1_desktop_pointer {
template<class Rows>
Coordinator::KeyboardMenuBinding Coordinator::media_binding(SourceRam ram,const MediaPage<Rows> &page,bool require_map) const {
    const auto parent=extra_binding(ram,page.menu.sites.child);
    const ::at1::source_ui::MediaSourceContext context{
        page.frame,page.child_pending,framework_depth_,{parent.object,parent.scope,parent.phase},framework_[2]};
    const auto observed=::at1::source_ui::observe_media_source(ram,context,page.menu,page.rows,page.read_rows,require_map);
    return observed?KeyboardMenuBinding{observed->object,page.generation,observed->scope,observed->phase}:KeyboardMenuBinding{};
}
} // namespace ps2::at1_desktop_pointer
