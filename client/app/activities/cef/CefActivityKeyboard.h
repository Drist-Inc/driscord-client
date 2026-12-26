#pragma once

#if defined(DRISCORD_CEF_ACTIVITIES)
#include "include/internal/cef_types_wrappers.h"
#include <cstdint>
#include <vector>

class QKeyEvent;

std::vector<CefKeyEvent> cefActivityKeyEvents(const QKeyEvent& event, bool release, uint32_t modifiers);
#endif
