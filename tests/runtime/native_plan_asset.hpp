#pragma once
#include "native_plan_probe.hpp"
namespace {
const bool registered_asset = (++native_probe::asset_registrations, true);
}
