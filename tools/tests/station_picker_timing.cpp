#include "../../src/display/station_picker_policy.h"
using namespace StationPickerPolicy;

constexpr Layout wide{320}, compact{240};
static_assert(wide.rowAt(53) == -1 && wide.rowAt(54) == 0 && wide.rowAt(122) == 0);
static_assert(wide.rowAt(123) == FOCUS && wide.rowAt(244) == FOCUS);
static_assert(wide.rowAt(245) == 2 && wide.rowAt(319) == 2 && wide.rowAt(320) == -1);
static_assert(compact.rowAt(40) == -1 && compact.rowAt(41) == 0 && compact.rowAt(91) == 0);
static_assert(compact.rowAt(92) == FOCUS && compact.rowAt(183) == FOCUS);
static_assert(compact.rowAt(184) == 2 && compact.rowAt(239) == 2 && compact.rowAt(240) == -1);
static_assert(rowIndex(0, 0, FOCUS) == -1 && rowIndex(-1, 3, FOCUS) == -1);
static_assert(rowIndex(0, 1, 0) == -1 && rowIndex(0, 1, FOCUS) == 0 && rowIndex(0, 1, 2) == -1);
static_assert(rowIndex(0, 2, 0) == -1 && rowIndex(1, 2, 2) == -1);
static_assert(rowIndex(0, 8, 0) == 7 && rowIndex(7, 8, 2) == 0);

static_assert(textOffset(5000, 0, false) == 0 && textOffset(999, -12, true) == 0);
static_assert(textOffset(1200, 10, false) == 0 && textOffset(1236, 10, false) == 1);
static_assert(textOffset(1560, 10, false) == 10 && textOffset(2760, 10, false) == 10);
static_assert(textOffset(2796, 10, false) == 9 && textOffset(3120, 10, false) == 0);
static_assert(textOffset(1248, 10, true) == 1 && textOffset(1680, 10, true) == 10);
static_assert(!idle(20000, 50, 0));  // Start counting after the list actually appeared.
static_assert(idle(20050, 50, 0));
static_assert(!idle(20100, 50, 19900));
static_assert(idle(39900, 50, 19900));
static_assert(!idle(0x10, 0xffffff00, 0xfffffff0));
static_assert(idle(20000, 0xffffff00, 0xfffffff0));
