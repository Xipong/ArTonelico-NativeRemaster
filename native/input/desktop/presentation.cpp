#include "at1_pointer_trace.hpp"
#include <cstdio>
// Seal immutable action images, apply present acknowledgements and publish geometry.
#include "coordinator.hpp"
#include "desktop_pointer.hpp"
#include "ps2/cpu.hpp"
#include "ps2/system.hpp"
#include "at1_source_menu_registry.hpp"
#include <algorithm>
#include <limits>
#include <type_traits>

namespace ps2::at1_desktop_pointer {
using ::at1::source_ui::native_menu_spec;

namespace {
bool same_choice(const at1_pointer::Snapshot &a, const at1_pointer::Snapshot &b) {
    if (!(a.binding==b.binding) || a.menu!=b.menu || a.count!=b.count || a.viewport.revision!=b.viewport.revision) return false;
    for (int i=0;i<a.count;++i) {
        const auto &x=a.items[i], &y=b.items[i];
        if (x.source!=y.source || x.selectable!=y.selectable || x.confirmable!=y.confirmable ||
            x.rect!=y.rect) return false;
    }
    return true;
}
bool same_menu(const at1_crafting_pointer::Snapshot &a, const at1_crafting_pointer::Snapshot &b) {
    if (!(a.binding==b.binding) || a.count!=b.count || a.craft_guard!=b.craft_guard || a.selector_flags!=b.selector_flags ||
        a.viewport.revision!=b.viewport.revision) return false;
    for (int i=0;i<a.count;++i) {
        const auto &x=a.items[i], &y=b.items[i];
        if (x.source!=y.source || x.flags!=y.flags || x.action_id!=y.action_id ||
            x.rect!=y.rect) return false;
    }
    return true;
}
}

void Coordinator::publish_surface(desktop_input::Surface surface) {
    switch (owner_) {
    case Owner::main_menu:
    case Owner::choice:
    case Owner::items:
    case Owner::items_confirmation:
    case Owner::recipe:
    case Owner::battle:
        surface.can_hover = true;
        break;
    case Owner::items_target:
        surface.can_hover = item_target_presented_.phase == 0;
        break;
    case Owner::shop:
        surface.can_hover = shop_presented_valid_ || shop_confirm_presented_valid_;
        break;
    default:
        break;
    }
    const bool current=visible_geometry_ && visible_geometry_->identity.source==surface.frame &&
        visible_geometry_->identity.epoch==epoch_ && visible_geometry_->identity.owner==std::uint32_t(owner_);
    transport_.publish(surface,current?visible_geometry_:desktop_input::GeometryReceipt{});
}
bool Coordinator::recover_system(std::uint64_t source,bool viewport_matches) {
    if (owner_!=Owner::pc_page || !viewport_matches) return false;
    at1_system_menu::PointerSnapshot pc;
    const auto through=at1_system_menu::recover_pointer_source(source,transport_.displayed_source(),environment_.revision(),pc);
    if (!through) return false;
    present_system(pc,true,through);
    return true;
}
void Coordinator::present_system(const at1_system_menu::PointerSnapshot &pc,bool viewport_matches,std::uint64_t equivalent_through) {
    if(pc_presented_generation_!=pc.generation) {
        if(!serial(menu_surface_))return;
    }
    if(!at1_system_menu::pointer_present(pc,menu_surface_,equivalent_through)){revoke_presented();return;}
    pc_presented_generation_=pc.generation;
    if (!viewport_matches) { at1_system_menu::pointer_revoke();transport_.clear();return; }
    desktop_input::Surface surface{desktop_input::SurfaceKind::menu,menu_surface_,pc.frame,false,!pc.root,
        !pc.root || std::any_of(pc.original.begin(),pc.original.end(),[](const auto &t){return t.shown;})};
    surface.can_hover=true;
    surface.equivalent_through=static_cast<std::uint32_t>(std::min<std::uint64_t>(equivalent_through,UINT32_MAX));
    if(pc.root)for(unsigned i=0;i<2;++i)if(pc.original[18+i].shown) {
        const auto &r=pc.original[18+i].bounds64;
        surface.drag_owner=epoch_;
        surface.drag_regions[i]={4+i,::at1::ui_coordinates::source::normalized_bounds(r,64)};
    }
    publish_surface(surface);
}
bool Coordinator::image_fresh(std::uint64_t source) const {
    if(frame_<source)return false;
    if(visible_geometry_)return visible_geometry_->identity.source==source &&
        visible_geometry_->identity.epoch==epoch_ && visible_geometry_->identity.owner==std::uint32_t(owner_) &&
        transport_.image_current(visible_geometry_);
    const auto age=frame_-source;
    return age<=2 || age-2<=transport_.source_history_ticks(source);
}
bool Coordinator::input_fresh(std::uint64_t frame) const {
    return frame_ >= frame && frame_ - frame <= 2;
}

bool Coordinator::same_geometry_actions(const MenuActions &a,const MenuActions &b) {
    if (a.epoch!=b.epoch || a.owner!=b.owner || a.viewport_matches!=b.viewport_matches || a.data.index()!=b.data.index()) return false;
    return std::visit([&](const auto &left) {
        using T = std::decay_t<decltype(left)>;
        const auto &right = std::get<T>(b.data);
        if constexpr (std::is_same_v<T, ShopActions>) {
            return left.shop_valid==right.shop_valid && left.quantity_valid==right.quantity_valid &&
                left.shop_confirmation_valid==right.shop_confirmation_valid &&
                (!left.shop_valid || at1_shop_pointer::same_surface(left.shop,right.shop)) &&
                (!left.quantity_valid || at1_shop_pointer::same_quantity(left.quantity,right.quantity)) &&
                (!left.shop_confirmation_valid || at1_shop_pointer::same_confirmation(left.shop_confirmation,right.shop_confirmation));
        } else if constexpr (std::is_same_v<T, ItemsActions>) {
            return left.items_list_valid==right.items_list_valid && left.items_empty_valid==right.items_empty_valid &&
                left.items_tabs_valid==right.items_tabs_valid &&
                (!(left.items_list_valid||left.items_empty_valid) || at1_items_pointer::same_surface(left.items,right.items)) &&
                (!left.items_tabs_valid || at1_items_categories::same_surface(left.item_tabs,right.item_tabs));
        } else if constexpr (std::is_same_v<T, ExtraPopup>) {
            return left.binding == right.binding && left.flags == right.flags &&
                left.rows==right.rows;
        } else if constexpr (std::is_same_v<T, TitleActions>) {
            return left==right;
        } else if constexpr (std::is_same_v<T, at1_dialogue_pointer::Snapshot>) {
            return left.context == right.context && left.rect == right.rect &&
                left.text == right.text && left.identity == right.identity;
        } else if constexpr (std::is_same_v<T, at1_pointer::Snapshot>) {
            return same_choice(left, right);
        } else if constexpr (std::is_same_v<T, at1_crafting_pointer::Snapshot>) {
            return same_menu(left, right);
        } else {
            return same_surface(left, right);
        }
    }, a.data);
}
void Coordinator::publish_geometry(const MenuImage &author) {
    const auto &s=*author;
    namespace pg=::at1::presented_geometry;
    if (!pg::active || pg::active.identity.source!=s.frame ||
        pg::active.identity.epoch!=s.epoch || pg::active.identity.owner!=std::uint32_t(s.owner)) return;
    try {
        pg::Source source;source.ticket=pg::active;
        if (!geometry_author_ || !same_geometry_actions(*geometry_author_,s))
            geometry_actions_revision_=source.ticket.identity.serial;
        geometry_author_=author;
        source.actions=geometry_author_;source.actions_revision=geometry_actions_revision_;
        const auto add=[&](auto r) {pg::add(source,{r.left,r.top,r.right,r.bottom});};
        if (s.owner==Owner::title_extra) {
            for (const auto &row : std::get<ExtraPopup>(s.data).rows) add(row);
        } else if (s.owner==Owner::title) {
            const auto &ui=std::get<TitleActions>(s.data);
            for(unsigned i=0;i<ui.count;++i) {
                const auto r=ui.rows[i];
                source.bounds[source.count++]={r.left,r.top,r.right,r.bottom};
            }
        } else if (s.owner==Owner::shop) {
            const auto &ui = std::get<ShopActions>(s.data);
            if(ui.shop_valid)for(const auto &r:ui.shop.rows)if(r.ordinal>=0)add(r.rect);
            if(ui.quantity_valid)add(ui.quantity.panel);
            if(ui.shop_confirmation_valid)for(const auto r:ui.shop_confirmation.rows)add(r);
        } else if (s.owner==Owner::choice) {
            const auto &ui = std::get<at1_pointer::Snapshot>(s.data);
            for(int i=0;i<ui.count && i<int(ui.items.size());++i)add(ui.items[i].rect);
        } else if (s.owner==Owner::main_menu) {
            const auto &ui = std::get<at1_crafting_pointer::Snapshot>(s.data);
            if (pg::parts!=static_cast<unsigned>(ui.count)) return;
            source.left_docked=true;
            for(int i=0;i<ui.count && i<int(ui.items.size());++i)add(ui.items[i].rect);
        } else if (s.owner==Owner::items) {
            const auto &ui = std::get<ItemsActions>(s.data);
            if(ui.items_list_valid)for(const auto &r:ui.items.rows)if(r.ordinal>=0)add(r.rect);
            if(ui.items_tabs_valid)for(const auto r:ui.item_tabs.tabs)add(r);
        } else if (s.owner==Owner::items_confirmation) {
            const auto &ui = std::get<at1_items_confirmation::Snapshot>(s.data);
            for(const auto r:ui.tabs)add(r);
        } else if (s.owner==Owner::items_target) {
            const auto &ui = std::get<at1_items_target::Snapshot>(s.data);
            for(const auto &r:ui.cards)if(r.visible)add(r.rect);
        } else if (s.owner==Owner::recipe) {
            const auto &ui = std::get<at1_recipe_pointer::Snapshot>(s.data);
            for(const auto &r:ui.rows)if(r.ordinal>=0)add(r.rect);
        } else if (s.owner==Owner::dialogue) {
            const auto &ui = std::get<at1_dialogue_pointer::Snapshot>(s.data);
            add(ui.rect);source.dialogue_serial=ui.side_serial;
            source.dialogue_slot=ui.context.slot;
        }
        pg::publish(std::move(source));
    } catch (const std::bad_alloc &) {} // no input admission without the immutable author
}
void Coordinator::flush(SourceRam ram) {
    presentation_.drain([&](auto ready) {
    for (auto &[source, result, ack_frame] : ready) {
        if (::at1::pointer_trace::enabled()) {
            const auto *g=result.geometry.get();
            std::fprintf(stderr,"[at1-pointer-ee-ack] frame=%llu source=%llu owner=%u source_owner=%u epoch=%llu revision=%llu shown=%u viewport=%u geometry=%llu geometry_owner=%u geometry_epoch=%llu geometry_revision=%llu current=%u\n",
                static_cast<unsigned long long>(frame_),static_cast<unsigned long long>(ack_frame),
                unsigned(owner_),source?unsigned(source->owner):0u,
                static_cast<unsigned long long>(epoch_),static_cast<unsigned long long>(environment_.revision()),
                unsigned(result.shown),unsigned(result.viewport_matches),
                static_cast<unsigned long long>(g?g->identity.source:0),g?g->identity.owner:0,
                static_cast<unsigned long long>(g?g->identity.epoch:0),
                static_cast<unsigned long long>(g?g->identity.viewport:0),
                unsigned(g && transport_.image_current(result.geometry)));
        }
        if (!result.shown || (source && (source->epoch != epoch_ || source->owner != owner_))) continue;
        if (owner_==Owner::pc_page && recover_system(ack_frame,result.viewport_matches)) continue;
        if (!source) {
            const auto &image=result.geometry;
            if (!result.viewport_matches || !image || !image->actions || image->identity.epoch!=epoch_ ||
                image->identity.owner!=std::uint32_t(owner_) || !transport_.image_current(image)) {
                if (visible_geometry_ && !transport_.image_current(visible_geometry_)) revoke_presented();
                continue;
            }
        }
        auto frame=source ? source->frame : ack_frame;
        const bool viewport_matches = (!source || source->viewport_matches) && result.viewport_matches;
        const auto *submitted_menu=source ? std::get_if<MenuImage>(&source->data) : nullptr;
        const MenuActions *actions=submitted_menu ? submitted_menu->get() : nullptr;
        auto geometry = std::move(result.geometry);
        if (geometry && geometry->actions && geometry->identity.source<=frame &&
            geometry->identity.epoch==epoch_ && geometry->identity.owner==std::uint32_t(owner_) &&
            geometry->identity.viewport==environment_.revision() && transport_.image_current(geometry)) {
            const auto *author=static_cast<const MenuActions *>(geometry->actions.get());
            if (author->frame==geometry->identity.source && author->epoch==epoch_ && author->owner==owner_) {
                // The exact retained color owns the action image. The mailbox
                // and renderer share it; an ACK never reconstructs or edits it.
                actions=author;
                frame=author->frame;
            } else geometry.reset();
        } else geometry.reset();
        if (!source && (!geometry || !actions->viewport_matches)) continue;
        const auto projected=[&]<class T>(const T &original) {
            auto image=original;
            if (geometry) {
                const at1_pointer::Viewport viewport{geometry->left,geometry->top,geometry->width,geometry->height,geometry->identity.viewport};
                if constexpr (std::is_same_v<T, ShopActions>)
                    image.shop.viewport=image.quantity.viewport=image.shop_confirmation.viewport=viewport;
                else if constexpr (std::is_same_v<T, ItemsActions>)
                    image.items.viewport=image.item_tabs.viewport=viewport;
                else image.viewport=viewport;
            }
            return image;
        };
        visible_geometry_=geometry;
        if (owner_==Owner::field) {
            auto *field = std::get_if<at1_field_pointer::Image>(&source->data);
            const auto playout_ticks=transport_.source_history_ticks(frame);
            if (frame_>=frame && frame_-frame>2+playout_ticks && !transport_.field_scene_current(frame))
                continue; // An older completion cannot revoke the visible field or a walk in progress.
            if (!field || frame_<frame || !viewport_matches ||
                !field_unblocked(ram) || field->frame!=frame ||
                field->viewport!=environment_.revision() || field->wide!=environment_.wide_layout() ||
                !field_.matches(*field,ram)) {
                transport_.clear();
                field_.revoke_picture();
                continue;
            }
            field_.remember(*field);
            desktop_input::Surface field_surface{desktop_input::SurfaceKind::menu,epoch_,frame,false,true};
            field_surface.scene_pointer=desktop_input::ScenePointer::field;
            publish_surface(field_surface);
            continue;
        }
        if ((!actions && std::holds_alternative<std::monostate>(source->data)) || !image_fresh(frame)) {
            revoke_presented();
            continue;
        }
        // Source keyboard ownership does not depend on a coordinate transform.
        // A mismatched viewport revokes pointer actions until a matching ACK.
        if (!viewport_matches && owner_!=Owner::pc_page && owner_!=Owner::main_menu && owner_!=Owner::choice &&
            owner_!=Owner::items_target && owner_!=Owner::items_confirmation && owner_!=Owner::recipe && owner_!=Owner::items && owner_!=Owner::battle && owner_!=Owner::save_slots && owner_!=Owner::title && owner_!=Owner::title_extra && owner_!=Owner::music_hall && owner_!=Owner::movie_theater && owner_!=Owner::gallery && owner_!=Owner::grathnode && owner_!=Owner::reyvateil && native_menu_spec(owner_)==nullptr) { revoke(); continue; }
        if (!viewport_matches) {
            main_cancel_pending_=false;main_cancel_image_={};
            transport_.clear();menu_.cancel();recipe_.cancel_actions();items_.cancel_actions();items_pending_=false;battle_.cancel();
            recipe_pending_=battle_pending_=false;
            battle_acked_.clear();
        }
        const auto publish_keyboard = [&](auto &navigation, const auto &live) {
            using Binding = std::decay_t<decltype(live)>;
            const auto &binding = std::get<Binding>(source->data);
            if (binding != live) return;
            transport_.clear();
            navigation = binding;
            desktop_input::keyboard_navigation().publish(frame_, environment_.revision());
        };
        if (owner_ == Owner::music_hall) {
            publish_keyboard(music_.navigation, media_binding(ram,music_));
        } else if (owner_ == Owner::grathnode) {
            publish_keyboard(grathnode_navigation_, grathnode_binding(ram));
        } else if (owner_ == Owner::reyvateil) {
            publish_keyboard(reyvateil_navigation_, reyvateil_binding(ram));
        } else if (owner_ == Owner::gallery) {
            publish_keyboard(gallery_navigation_, gallery_binding(ram));
        } else if (owner_ == Owner::movie_theater) {
            publish_keyboard(movie_.navigation, media_binding(ram,movie_));
        } else if (owner_ == Owner::title_extra) {
            const auto live = extra_binding(ram);
            if (!actions) {
                publish_keyboard(extra_navigation_, live);
            } else if (std::get<ExtraPopup>(actions->data).binding == live) {
                extra_navigation_ = live;
                desktop_input::keyboard_navigation().publish(frame_, environment_.revision());
                if (geometry && viewport_matches) {
                    menu_surface_ = geometry->actions_revision;
                    desktop_input::Surface surface{desktop_input::SurfaceKind::menu,menu_surface_,frame};
                    surface.can_hover = true;
                    publish_surface(surface);
                } else transport_.clear();
            } else revoke_presented();
        } else if (owner_ == Owner::title) {
            const auto binding=actions ? std::get<TitleActions>(actions->data).binding : std::get<KeyboardMenuBinding>(source->data);
            if (binding!=title_binding(ram)) { revoke_presented(); continue; }
            title_navigation_=binding;
            const bool start=binding.phase==1;
            if (!start) desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
            if (actions && geometry && viewport_matches) {
                menu_surface_=geometry->actions_revision;
                // The original Press Start callback accepts Circle. Its single
                // caption uses the generation-checked, one-shot confirm pulse.
                const auto kind=start ? desktop_input::SurfaceKind::dialogue : desktop_input::SurfaceKind::menu;
                desktop_input::Surface surface{kind,menu_surface_,frame,start};
                surface.can_hover=!start;
                publish_surface(surface);
            } else transport_.clear();
        } else if (owner_ == Owner::save_slots) {
            publish_keyboard(save_navigation_, save_binding(ram));
        } else if (owner_==Owner::pc_page) {
            present_system(std::get<at1_system_menu::PointerSnapshot>(source->data),viewport_matches,0);
        } else if (native_menu_spec(owner_)!=nullptr) {
            std::optional<ShopActions> displayed_shop;
            if (owner_==Owner::shop) displayed_shop=projected(std::get<ShopActions>(actions->data));
            const auto *shop=displayed_shop ? &*displayed_shop : nullptr;
            const auto &binding = shop ? shop->equipment : std::get<KeyboardMenuBinding>(source->data);
            if (!(binding == keyboard_menu_binding(ram))) continue;
            if(shop) {
                const bool confirmation=shop->shop_confirmation_valid && geometry && viewport_matches && shop->shop_confirmation.binding==shop_confirmation_binding(ram) && at1_shop_pointer::confirmation_rows_match(ram,shop->shop_confirmation);
                if(confirmation!=shop_confirm_presented_valid_ || (confirmation&&!at1_shop_pointer::same_confirmation(shop_confirm_presented_,shop->shop_confirmation))){
                    transport_.clear();shop_confirm_pending_=-1;if(!serial(menu_surface_))return;
                }
                shop_confirm_presented_=shop->shop_confirmation;shop_confirm_presented_valid_=confirmation;
                const bool quantity=shop->quantity_valid && geometry && viewport_matches && shop->quantity.binding==shop_quantity_binding(ram) && at1_shop_pointer::quantity_matches(ram,shop->quantity);
                if(quantity!=quantity_presented_valid_ || (quantity&&!at1_shop_pointer::same_quantity(quantity_presented_,shop->quantity))) {
                    transport_.clear();quantity_operand_=0;if(!serial(menu_surface_))return;
                }
                quantity_presented_=shop->quantity;quantity_presented_valid_=quantity;
                const bool pointer=shop->shop_valid && geometry && viewport_matches && shop->shop.binding==shop_binding(ram) && shop_.active(ram);
                if(pointer!=shop_presented_valid_ || (pointer&&!at1_shop_pointer::same_surface(shop_presented_,shop->shop))) {
                    transport_.clear();shop_.cancel_actions();shop_pending_=false;if(!serial(menu_surface_))return;
                }
                shop_presented_=shop->shop;shop_presented_valid_=pointer;
                if(pointer||quantity||confirmation)publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,frame,false,true,true});
                else transport_.clear();
            } else transport_.clear(); // other source-owned native menus remain keyboard-only
            equipment_navigation_=binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::battle) {
            auto &image = std::get<at1_battle_pointer::Snapshot>(source->data);
            if (!(image.binding==battle_identity_) || consumed_battle_==image.binding.generation) continue;
            const bool pointer=viewport_matches;
            image.playout_ticks=transport_.source_history_ticks(image.frame);
            if (!pointer || !battle_presented_valid_ || !at1_battle_pointer::same_identity_surface(battle_presented_,image)) {
                transport_.clear(); battle_.cancel(); battle_pending_=false;
                battle_acked_.clear();
                if (!serial(menu_surface_)) return;
            }
            battle_presented_=image; battle_presented_valid_=pointer;
            const bool target=image.binding.stage==at1_battle_pointer::Stage::target;
            if (pointer) {
                battle_acked_.remember(image);
                desktop_input::Surface surface{desktop_input::SurfaceKind::menu,menu_surface_,frame,false,target,true};
                surface.scene_pointer=target ? desktop_input::ScenePointer::battle_targets : desktop_input::ScenePointer::battle_commands;
                publish_surface(surface);
            }
            else transport_.clear(); // source ACK admits keys, never guessed wide hits
            battle_navigation_=image.binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if(owner_==Owner::items_target) {
            const auto ui = projected(std::get<at1_items_target::Snapshot>(actions->data));
            if(ui.binding!=item_target_.binding()||!at1_items_target::active(ram,item_target_.binding()))continue;
            const bool pointer=viewport_matches&&geometry;
            if(pointer!=item_target_presented_valid_||(pointer&&!at1_items_target::same_surface(item_target_presented_,ui))){
                transport_.clear();item_target_pending_=-1;if(!serial(menu_surface_))return;
            }
            item_target_presented_=ui;item_target_presented_valid_=pointer;
            if(pointer)publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,frame,false,true});else transport_.clear();
            items_navigation_=items_.binding();desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if(owner_==Owner::items_confirmation) {
            const auto ui = projected(std::get<at1_items_confirmation::Snapshot>(actions->data));
            if(!(ui.binding==items_.binding())||!at1_items_confirmation::active(ram,items_.binding()))continue;
            const bool pointer=viewport_matches&&geometry;
            if(pointer!=item_confirm_presented_valid_ || (pointer&&!at1_items_confirmation::same_surface(item_confirm_presented_,ui))) {
                transport_.clear();item_confirm_pending_=-1;if(!serial(menu_surface_))return;
            }
            item_confirm_presented_=ui;item_confirm_presented_valid_=pointer;
            if(pointer)publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,frame,false,true});else transport_.clear();
            items_navigation_=items_.binding();desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::items) {
            const auto ui = projected(std::get<ItemsActions>(actions->data));
            const auto binding=items_.binding();
            if (((ui.items_list_valid||ui.items_empty_valid) && !(ui.items.binding==binding)) ||
                (ui.items_tabs_valid && !(ui.item_tabs.binding==binding))) continue;
            const bool lists=(ui.items_list_valid&&items_.active(ram))||(ui.items_empty_valid&&items_.empty_active(ram));
            const bool tabs=ui.items_tabs_valid&&at1_items_categories::active(ram,binding);
            if(!lists&&!tabs)continue;
            // An empty list has no row hit geometry. Its cancel-only surface is
            // backed by the completed category draw, not a fabricated list row.
            const bool list_pointer=lists && (!ui.items_empty_valid||tabs) && viewport_matches && geometry;
            const bool tab_pointer=tabs && viewport_matches && geometry;
            if (list_pointer!=items_presented_valid_ || tab_pointer!=item_tabs_presented_valid_ ||
                (list_pointer&&!at1_items_pointer::same_surface(items_presented_,ui.items)) ||
                (tab_pointer&&!at1_items_categories::same_surface(item_tabs_presented_,ui.item_tabs))) {
                transport_.clear(); items_.cancel_actions(); items_pending_=false;
                if (!serial(menu_surface_)) return;
            }
            items_presented_=ui.items; items_presented_valid_=list_pointer;
            item_tabs_presented_=ui.item_tabs;item_tabs_presented_valid_=tab_pointer;
            if(items_presented_valid_||item_tabs_presented_valid_) publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,frame,false,items_presented_valid_,true});
            else transport_.clear(); // keyboard uses source ACK, never guessed wide coordinates
            items_navigation_=binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::recipe) {
            const auto ui = projected(std::get<at1_recipe_pointer::Snapshot>(actions->data));
            if (!(ui.binding==recipe_.binding()) || consumed_recipe_==ui.binding.generation) continue;
            if (!recipe_presented_valid_ || !at1_recipe_pointer::same_surface(recipe_presented_,ui) || !geometry) {
                transport_.clear(); recipe_.cancel_actions(); recipe_pending_=false;
                if (!serial(menu_surface_)) return;
            }
            recipe_presented_=ui; recipe_presented_valid_=viewport_matches && geometry;
            if (recipe_presented_valid_) publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,frame,false,(ui.selector_flags&0x400)!=0,true});
            else transport_.clear(); // source ACK admits keys, never guessed wide hits
            recipe_navigation_=ui.binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::choice) {
            const auto ui = projected(std::get<at1_pointer::Snapshot>(actions->data));
            if (!(ui.binding==choice_.binding()) || consumed_choice_==ui.binding.generation) continue;
            // Runtime supplies only native lifetime. Its old same-clock queue is
            // not submitted: all consumers share THIS producer-token mailbox.
            const bool pointer=viewport_matches && geometry;
            if (pointer!=choice_presented_valid_ || (pointer&&!same_choice(choice_presented_,ui))) {
                transport_.clear();
                choice_bridge_.cancel();
                if (!serial(menu_surface_)) return;
            }
            choice_presented_valid_=pointer;
            if (pointer) {
                choice_presented_=ui;
                publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,frame,false,false});
            }
            // The original selector accepts keys independently of pointer geometry.
            choice_navigation_=ui.binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        } else if (owner_==Owner::dialogue) {
            const auto &ui = std::get<at1_dialogue_pointer::Snapshot>(actions->data);
            if (!geometry || !ui.frame) {
                dialogue_.revoke_presented();
                continue;
            }
            dialogue_.publish_presented(ram,ui,frame_,geometry);
        } else if (owner_==Owner::main_menu) {
            const auto ui = projected(std::get<at1_crafting_pointer::Snapshot>(actions->data));
            if (!(ui.binding==main_menu_binding()) || consumed_menu_==ui.binding.generation) continue;
            if (!presented_valid_ || !same_menu(presented_,ui)) {
                main_cancel_pending_=false;main_cancel_image_={};
                transport_.clear();
                if (!serial(menu_surface_)) return;
            }
            presented_=ui; presented_valid_=viewport_matches && geometry;
            if (presented_valid_) publish_surface({desktop_input::SurfaceKind::menu,menu_surface_,frame,false,(ui.selector_flags&0x400)!=0});
            else transport_.clear();
            main_navigation_=ui.binding;
            desktop_input::keyboard_navigation().publish(frame_,environment_.revision());
        }
    }
    });
}

void Coordinator::on_frame_submitted(SourceRam ram,std::uint64_t frame,
                                     bool viewport_matches,unsigned playout_ticks) {
    // system::vblank increments g_frames BEFORE on_vblank/post_present. Seal
    // the existing collection token FIRST; do not begin/reset the next interval.
    refresh(ram,false);
    if (presentation_.has_acknowledged())flush(ram);
    if (::at1::pointer_trace::enabled()) {
        const auto &ticket=::at1::presented_geometry::active;
        std::fprintf(stderr,"[at1-pointer-ee-submit] frame=%llu collection=%llu owner=%u enabled=%u clock=%u viewport=%u revision=%llu ticket=%llu parts=%u\n",
            static_cast<unsigned long long>(frame),static_cast<unsigned long long>(collection_token_),
            unsigned(owner_),unsigned(enabled_),unsigned(clock_ok(frame)),unsigned(viewport_matches),
            static_cast<unsigned long long>(environment_.revision()),
            static_cast<unsigned long long>(ticket.identity.source),::at1::presented_geometry::parts);
    }
    if (!enabled_ || !clock_ok(frame) || frame<=last_submitted_ || collection_token_!=frame) { revoke(); return; }

    last_submitted_=frame;
    const auto limit = input_receipt_base + std::min(playout_ticks, 1u);
    const bool pc=owner_==Owner::pc_page;
    if (pc) at1_system_menu::record_pointer_source(frame,environment_.revision(),viewport_matches);
    const bool image_can_recover=pc || bool(::at1::presented_geometry::active);
    auto *source = presentation_.submit(frame, limit, image_can_recover);
    if (source) collect_submission(*source, ram, viewport_matches);
    else if (image_can_recover && !pc) {
        // The render submission owns these actions once its source roster
        // has been sealed, even when all EE snapshot slots are occupied.
        Submitted image(frame);
        collect_submission(image,ram,viewport_matches);
    }
    begin_collection(frame + 1);
    if (!source && !image_can_recover) revoke();
}
void Coordinator::collect_submission(Submitted &s, SourceRam ram,
                                     bool viewport_matches) try {
    const auto frame = s.frame;
    s.epoch=epoch_; s.owner=owner_;
    s.viewport_matches=viewport_matches;
    if (owner_ == Owner::field) {
        const auto field = field_.collected(ram,frame);
        if (viewport_matches && field.frame == frame && field_unblocked(ram)) s.data = field;
    } else if (owner_ == Owner::pc_page) {
        auto &pc = s.data.emplace<at1_system_menu::PointerSnapshot>();
        if (!at1_system_menu::pointer_collect(frame, environment_.revision(), pc)) s.data.emplace<std::monostate>();
    } else if (owner_ == Owner::music_hall) {
        if (music_.evidence.token()==frame && music_.evidence.collected().object && music_.evidence.collected()==media_binding(ram,music_))
            s.data = music_.evidence.collected();
    } else if (owner_ == Owner::grathnode) {
        if (grathnode_evidence_.token()==frame && grathnode_evidence_.collected().source.object && grathnode_evidence_.collected()==grathnode_binding(ram))
            s.data = grathnode_evidence_.collected();
    } else if (owner_ == Owner::reyvateil) {
        if (reyvateil_collected_frame_==frame && reyvateil_collected_.source.object && reyvateil_collected_==reyvateil_binding(ram))
            s.data = reyvateil_collected_;
    } else if (owner_ == Owner::gallery) {
        if (gallery_evidence_.token()==frame && gallery_evidence_.collected().source.object && gallery_evidence_.collected()==gallery_binding(ram))
            s.data = gallery_evidence_.collected();
    } else if (owner_ == Owner::movie_theater) {
        if (movie_.evidence.token()==frame && movie_.evidence.collected().object && movie_.evidence.collected()==media_binding(ram,movie_))
            s.data = movie_.evidence.collected();
    } else if (owner_ == Owner::title_extra) {
        if (extra_evidence_.token()==frame && extra_evidence_.collected().object && extra_evidence_.collected()==extra_binding(ram)) {
            if (extra_popup_.binding == extra_evidence_.collected()) s.emplace_menu<ExtraPopup>(extra_popup_);
            else s.data = extra_evidence_.collected();
        }
    } else if (owner_ == Owner::title) {
        if (title_evidence_.token()==frame && title_evidence_.collected().object && title_evidence_.collected()==title_binding(ram)) {
            if (title_collected_.rows[0].right>title_collected_.rows[0].left)
                s.emplace_menu<TitleActions>(title_collected_);
            else s.data=title_evidence_.collected();
        }
    } else if (owner_ == Owner::save_slots) {
        if (save_evidence_.token()==frame && save_evidence_.collected().object && save_evidence_.collected()==save_binding(ram))
            s.data = save_evidence_.collected();
    } else if (native_menu_spec(owner_) != nullptr) {
        if (equipment_collected_frame_ != frame || !equipment_collected_.object ||
            equipment_collected_ != keyboard_menu_binding(ram)) return;
        if (owner_ != Owner::shop) {
            s.data = equipment_collected_;
            return;
        }
        auto &ui = s.emplace_menu<ShopActions>();
        ui.equipment = equipment_collected_;
        ui.shop_valid=shop_collected_valid_ && shop_collected_.frame==frame && shop_collected_.binding==shop_binding(ram);
        if (ui.shop_valid) ui.shop=shop_collected_;
        ui.quantity_valid=quantity_collected_valid_ && quantity_collected_.frame==frame && quantity_collected_.binding==shop_quantity_binding(ram);
        if (ui.quantity_valid) ui.quantity=quantity_collected_;
        ui.shop_confirmation_valid=shop_confirm_collected_valid_ && shop_confirm_collected_.frame==frame && shop_confirm_collected_.binding==shop_confirmation_binding(ram);
        if (ui.shop_confirmation_valid) ui.shop_confirmation=shop_confirm_collected_;
    } else if (owner_ == Owner::main_menu) {
        if (collected_valid_ && collected_.frame==frame && consumed_menu_!=collected_.binding.generation)
            s.emplace_menu<at1_crafting_pointer::Snapshot>(collected_);
    } else if (owner_ == Owner::battle) {
        if (battle_collected_valid_ && battle_collected_.frame==frame && consumed_battle_!=battle_collected_.binding.generation)
            s.data = battle_collected_;
    } else if (owner_ == Owner::items_target) {
        if (item_target_collected_valid_ && item_target_collected_.frame==frame && at1_items_target::active(ram,item_target_.binding()))
            s.emplace_menu<at1_items_target::Snapshot>(item_target_collected_);
    } else if (owner_ == Owner::items_confirmation) {
        if (item_confirm_collected_valid_ && item_confirm_collected_.frame==frame && at1_items_confirmation::active(ram,items_.binding()))
            s.emplace_menu<at1_items_confirmation::Snapshot>(item_confirm_collected_);
    } else if (owner_ == Owner::items) {
        const bool list = items_collected_valid_ && items_collected_.frame==frame && items_.active(ram);
        const bool tabs = item_tabs_collected_valid_ && item_tabs_collected_.frame==frame && at1_items_categories::active(ram,items_.binding());
        if (!list && !tabs) return;
        auto &ui = s.emplace_menu<ItemsActions>();
        ui.items_list_valid = list;
        ui.items_tabs_valid = tabs;
        if (list) ui.items = items_collected_;
        if (tabs) {
            ui.item_tabs = item_tabs_collected_;
            if (!list) ui.items_empty_valid = items_.empty_snapshot(ram, frame, ui.item_tabs.viewport, ui.items);
        }
    } else if (owner_ == Owner::recipe) {
        if (recipe_collected_valid_ && recipe_collected_.frame==frame && consumed_recipe_!=recipe_collected_.binding.generation)
            s.emplace_menu<at1_recipe_pointer::Snapshot>(recipe_collected_);
    } else if (owner_ == Owner::choice) {
        if (choice_collected_valid_ && choice_collected_.frame==frame && consumed_choice_!=choice_collected_.binding.generation)
            s.emplace_menu<at1_pointer::Snapshot>(choice_collected_);
    } else if (owner_ == Owner::dialogue) {
        if (const auto *draw=dialogue_.completed(); draw && draw->frame==frame)
            s.emplace_menu<at1_dialogue_pointer::Snapshot>(*draw);
    }
    if (const auto *actions = std::get_if<MenuImage>(&s.data)) publish_geometry(*actions);
} catch (const std::bad_alloc &) {
    s.data.emplace<std::monostate>(); // no action admission without its immutable image
}
bool Coordinator::on_frame_presented(std::uint64_t frame, bool success, bool source_viewport_matches,
                                     std::uint32_t timeline, desktop_input::GeometryReceipt geometry) {
    return presentation_.acknowledge(frame, timeline, {success, source_viewport_matches, std::move(geometry)});
}
} // namespace ps2::at1_desktop_pointer
