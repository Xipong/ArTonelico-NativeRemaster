#pragma once

#include "at1_room_objects.hpp"

namespace at1::field {

struct RoomTick {
    RoomSlotMask enabled;
    RoomSlotMask runnable;
    RoomSlotMask attachment_dirty;
    RoomSlotMask ambient;
    RoomSlotMask ambient_waiting;
};

inline RoomTick room_tick;

} // namespace at1::field
