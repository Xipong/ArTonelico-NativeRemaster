#pragma once

#include "at1_field_volumes.hpp"
#include "at1_guest_source_ram.hpp"
#include "at1_room_volume_index.hpp"
#include "at1_scene_registry.hpp"

namespace ps2::at1_field_movement_source {

namespace motion = ::at1::field_grid;

const motion::ClipRules& clip_rules();

[[nodiscard]] inline float read_float(std::uint32_t address) { return std::bit_cast<float>(ld32(address)); }
inline void write_float(std::uint32_t address, float value) { st32(address, std::bit_cast<std::uint32_t>(value)); }

[[nodiscard]] inline motion::Position read_position(std::uint32_t address) {
    return {read_float(address), read_float(address + 4), read_float(address + 8), read_float(address + 12)};
}

inline void write_position(std::uint32_t address, const motion::Position& position) {
    static_assert(sizeof(motion::Position) == sizeof(Reg128));
    st128(address, std::bit_cast<Reg128>(position));
}

[[nodiscard]] inline bool same_position(motion::Position a, motion::Position b) {
    using Components = std::array<std::uint32_t, 4>;
    return std::bit_cast<Components>(a) == std::bit_cast<Components>(b);
}

[[nodiscard]] inline int height_steps(std::uint32_t actor) {
    return std::bit_cast<std::int16_t>(ld16(actor + 14)) - std::bit_cast<std::int16_t>(ld16(actor + 12));
}

[[nodiscard]] inline motion::ActorMovement read_actor(std::uint32_t actor) {
    return {read_position(actor + 96), read_float(actor + 24), read_float(actor + 1556),
            read_float(actor + 1560), read_float(actor + 1568), height_steps(actor), bool(ld32(actor + 1596) & 1u)};
}

[[nodiscard]] inline motion::RoomVolume read_room_volume(std::uint32_t address, bool read_contact_mode = false) {
    const auto flags = ld32(address + 176);
    if ((flags & 0x300u) != 0x300u) return {.flags = flags};
    unsigned mode = 0;
    if (read_contact_mode) mode = (ld32(at1_room_volume_index::descriptor(address) + 36u) >> 21u) & 3u;
    using namespace at1_room_geometry;
    const auto& volume = geometry.at(address);
    return {volume.extent.cells(), volume.extent.coordinate(Plane::Bottom), volume.extent.coordinate(Plane::Top),
            mode, flags, volume.world};
}

[[nodiscard]] inline const motion::CollisionField* read_field(std::uint32_t map) {
    return motion::collision_owner().field(guest_source_ram(), map);
}

// Query room bounds through the spatial owner and keep the NPC pass separate.
class LiveVolumes {
public:
    LiveVolumes(std::uint32_t actor, const motion::CollisionField* field) : actor_(actor), field_(field) {}

    [[nodiscard]] bool wall_covered(motion::CellIndex cell, int lower, int upper) const {
        return for_room_objects(at1_room_volume_index::index.cell(cell),
                                [&](auto object) { return read_room_volume(object).covers(cell, lower, upper); });
    }

    [[nodiscard]] bool overlaps_npcs(const motion::ActorMovement& actor, const motion::Position& probe) const {
        return for_npcs([&](auto other) {
            const auto npc = read_npc(other, actor);
            return motion::npc_volume_active(field_, actor, probe, npc) &&
                   motion::disk_overlaps(npc.world_bounds().contour(), {}, probe.horizontal(), actor.radius);
        });
    }

    [[nodiscard]] bool overlaps_room_objects(const motion::ActorMovement& actor, const motion::Position& probe) const {
        return for_room_objects(at1_room_volume_index::index.disk(probe.horizontal(), actor.radius), [&](auto object) {
            const auto room = read_room_volume(object, true);
            return motion::room_volume_active(actor, probe, room) &&
                   motion::disk_overlaps(room.world.contour(), {}, probe.horizontal(), actor.radius);
        });
    }

    [[nodiscard]] float object_support(const motion::ActorMovement& actor, float height) const {
        for_room_objects(at1_room_volume_index::index.disk(actor.position.horizontal(), actor.radius), [&](auto object) {
            height = motion::room_support(actor, read_room_volume(object), height);
            return false;
        });
        return height;
    }

    void set_step_control(float value) const {
        write_float(actor_ + 1564, value);
    }

    [[nodiscard]] int vacant_slot_charge() const { return vacant_slot_charge_; }

    template<class Step>
    void resolve_contacts(const motion::FieldMovement<LiveVolumes>& sweep, motion::Position& candidate,
                          float& pending_height, bool& corrected, Step&& step) const {
        for_npcs([&](auto other) {
            const auto actor = sweep.actor_at(candidate);
            corrected |= motion::resolve_npc_contact(field_, actor, read_npc(other, actor), candidate);
            return false;
        });
        bool room_correction = false;
        const auto radius = sweep.actor_at(candidate).radius;
        const auto query = [&](motion::Point point) {
            // The authored edge sentinel rounds to zero for a zero or tiny disk.
            if (radius >= 0.0f && radius < 0x1p-30f) return at1_room_volume_index::active_room_objects.occupied();
            return at1_room_volume_index::index.disk(point, radius);
        };
        auto candidates = query(candidate.horizontal());
        const bool changed_height = for_room_objects(candidates, [&](auto object) {
            const auto prior = candidate.horizontal();
            const auto before = pending_height;
            room_correction |= motion::resolve_room_contact(sweep.actor_at(candidate), read_room_volume(object, true),
                                                           candidate, room_correction, step);
            if (candidate.x != prior.x || candidate.z != prior.z) candidates = query(candidate.horizontal());
            return before != pending_height;
        });
        if (!changed_height) corrected |= room_correction;
    }

private:
    template<class Visit>
    bool for_room_objects(const at1_room_volume_index::RoomSlotMask& candidates, Visit&& visit) const {
        const auto& objects = at1_room_volume_index::active_room_objects;
        const auto charge_vacant = [&](unsigned first, unsigned limit) {
            vacant_slot_charge_ += 7 * int(limit - first - objects.occupied().count(first, limit));
        };
        unsigned cursor = 0;
        for (auto slot = candidates.next(cursor); slot != objects.slot_count; slot = candidates.next(cursor)) {
            charge_vacant(cursor, slot);
            if (visit(objects.at(slot))) return true;
            cursor = slot + 1;
        }
        charge_vacant(cursor, objects.slot_count);
        return false;
    }

    template<class Visit>
    bool for_npcs(Visit&& visit) const {
        using namespace at1_scene_registry;
        constexpr std::uint32_t scene_actors[] = {0xd0af00, 0xd0b0d0};
        unsigned cursor = 1;
        for (auto slot = actors.next(cursor); slot != slot_count; slot = actors.next(cursor)) {
            vacant_slot_charge_ += 7 * int(slot - cursor);
            const auto other = actor_at(slot);
            if (other != scene_actors[0] && other != scene_actors[1] && visit(other)) return true;
            cursor = slot + 1;
        }
        vacant_slot_charge_ += 7 * int(slot_count - cursor);
        return false;
    }

    [[nodiscard]] motion::NpcVolume read_npc(std::uint32_t other, const motion::ActorMovement& actor) const {
        return {other == actor_ ? actor.position : read_position(other + 96),
                {read_float(other + 32), read_float(other + 40)}, height_steps(other), ld32(other + 416)};
    }

    std::uint32_t actor_;
    const motion::CollisionField* field_;
    // The remaining EE scheduler still accounts for virtual time between
    // operations. Charge the deleted scans by gaps in the occupied slots.
    mutable int vacant_slot_charge_{};
};

inline void sweep(Cpu& c) {
    const auto actor = c.r[5].w[0], destination = c.r[6].w[0], proposed = c.r[7].w[0], height_address = c.r[8].w[0];
    const auto* field = read_field(c.r[4].w[0]);
    LiveVolumes volumes(actor, field);
    const auto before = read_position(destination), suggestion = read_position(proposed);
    auto candidate = suggestion;
    const auto previous_height = read_float(height_address);
    auto height = previous_height;
    const motion::FieldMovement movement(volumes, field, clip_rules(), read_actor(actor), proposed == actor + 96);
    const auto result = movement.sweep(before, candidate, height);
    if (!same_position(suggestion, candidate)) write_position(proposed, candidate);
    if (std::bit_cast<std::uint32_t>(height) != std::bit_cast<std::uint32_t>(previous_height)) write_float(height_address, height);
    if (result != decltype(movement)::Result::Blocked && proposed != destination && !same_position(before, candidate)) {
        write_position(destination, candidate);
    }
    c.budget -= 400 + volumes.vacant_slot_charge();
    c.r[2].d[0] = static_cast<std::uint32_t>(result);
    c.pc = c.r[31].w[0];
}

inline void attempt_step(Cpu& c) {
    const auto actor = c.r[4].w[0], proposed = c.r[5].w[0];
    const auto* field = read_field(motion::kActiveField);
    LiveVolumes volumes(actor, field);
    auto candidate = read_position(proposed);
    float height = 0.0f;
    const motion::FieldMovement movement(volumes, field, clip_rules(), read_actor(actor), proposed == actor + 96);
    const bool stepped = movement.try_step(candidate, height, std::bit_cast<float>(c.f[12]), c.r[6].d[0] == 1u);
    if (stepped) write_float(proposed + 4, candidate.y);
    write_float(c.r[7].w[0], height);
    c.r[2].d[0] = stepped;
    c.budget -= 140 + volumes.vacant_slot_charge();
    c.pc = c.r[31].w[0];
}

[[nodiscard]] inline motion::Surface read_surface(std::uint32_t address) {
    return motion::decode_surface({ld8(address), ld8(address + 1), ld8(address + 2)});
}

inline void ramp_join(Cpu& c) {
    c.r[2].d[0] = motion::joins_ramp({c.r[4].sw[0], c.r[4].sw[1]},
                                    read_surface(c.r[5].w[0]), read_surface(c.r[6].w[0]));
    c.budget -= 24;
    c.pc = c.r[31].w[0];
}

inline void overlaps_dynamic_volumes(Cpu& c) {
    const auto actor = c.r[4].w[0];
    const LiveVolumes volumes(actor, read_field(motion::kActiveField));
    const auto state = read_actor(actor);
    const auto probe = read_position(c.r[5].w[0]);
    c.r[2].d[0] = volumes.overlaps_npcs(state, probe) || volumes.overlaps_room_objects(state, probe);
    c.budget -= 110 + volumes.vacant_slot_charge();
    c.pc = c.r[31].w[0];
}

inline void strict_terrain_obstacle(Cpu& c) {
    const auto* field = read_field(c.r[4].w[0]);
    const auto actor = read_actor(c.r[5].w[0]);
    const auto probe = read_position(c.r[6].w[0]);
    st32(c.r[7].w[0], 0);

    const auto expected = motion::cells_for_position(probe.horizontal(), false);
    const auto top = motion::body_top(actor, probe);
    bool blocked = false;
    for (const auto index : std::span(expected.order).first(expected.size)) {
        const auto* cell = field ? field->cell(index.x, index.z) : nullptr;
        if (!cell || !cell->valid) continue;
        for (const auto& layer : field->layers(*cell)) {
            if (!(layer.category & 1u) && (layer.start_y <= top || probe.y <= layer.end_y)) continue;
            if (motion::disk_overlaps(layer.footprint(), cell->origin, probe.horizontal(), actor.radius)) {
                blocked = true;
                break;
            }
        }
        if (blocked) break;
    }
    c.budget -= 145;
    c.r[2].d[0] = blocked;
    c.pc = c.r[31].w[0];
}

inline void classify(Cpu& c) {
    const auto actor_address = c.r[4].w[0], record = c.r[5].w[0];
    const auto index_address = c.r[6].w[0] + 8 * c.r[7].w[0];
    const motion::CellIndex index{std::bit_cast<std::int32_t>(ld32(index_address)),
                                  std::bit_cast<std::int32_t>(ld32(index_address + 4))};
    const auto* field = read_field(motion::kActiveField);
    const auto* cell = field ? field->cell(index.x, index.z) : nullptr;
    const auto layer = c.r[9].w[0];
    std::optional<motion::LayerContact> hit;
    LiveVolumes volumes(actor_address, field);
    if (cell && cell->valid && layer < cell->size) {
        hit = motion::classify_layer(volumes, clip_rules(), read_actor(actor_address), read_position(c.r[10].w[0]),
                                     index, cell->origin, field->layers(*cell), layer);
    }
    if (hit) {
        st8(record, static_cast<std::uint8_t>(hit->surface.shape | (hit->surface.category << 5)));
        if (hit->force_wall) st32(c.r[11].w[0], 1);
    }
    c.r[2].d[0] = !hit.has_value();
    c.budget -= 85 + volumes.vacant_slot_charge();
    c.pc = c.r[31].w[0];
}

inline void edge_displacement(Cpu& c) {
    const auto output = c.r[4].w[0];
    const auto projection = motion::project_edge(read_position(c.r[5].w[0]), read_position(c.r[6].w[0]),
        read_position(c.r[7].w[0]), std::bit_cast<float>(c.f[12]));
    write_position(output, projection.displacement);
    c.r[2].d[0] = projection.touches;
    c.budget -= 58;
    c.pc = c.r[31].w[0];
}

inline void wall_covered(Cpu& c) {
    const LiveVolumes volumes(0, nullptr);
    c.r[2].d[0] = volumes.wall_covered({c.r[4].sw[0], c.r[5].sw[0]}, c.r[6].sw[0], c.r[7].sw[0]);
    c.budget -= 45 + volumes.vacant_slot_charge();
    c.pc = c.r[31].w[0];
}

} // namespace ps2::at1_field_movement_source
