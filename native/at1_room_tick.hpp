#pragma once

#include "at1_room_objects.hpp"

namespace at1::field {

struct RoomTick {
    RoomSlotMask enabled;
    RoomSlotMask runnable;
    RoomSlotMask attachment_dirty;
    RoomSlotMask ambient;
    RoomSlotMask ambient_waiting;

    void erase(unsigned slot) {
        enabled.set(slot, false);
        runnable.set(slot, false);
        attachment_dirty.set(slot, false);
        ambient.set(slot, false);
        ambient_waiting.set(slot, false);
    }
};

inline RoomTick room_tick;

} // namespace at1::field
