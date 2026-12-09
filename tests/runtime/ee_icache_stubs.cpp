// Fixture boundaries only. EE kernel, INTC/DMAC registers, context save/restore,
// interrupt-enable entrypoints, module matching and native dispatcher are production sources.
// Only dynamic compilation and unrelated peripherals are stubbed. The test
// supplies two real native UnitFn functions; production dispatch selects them.
#include "../fixtures/ee_device_boundaries.hpp"
