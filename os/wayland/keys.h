// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_KEYS_INCLUDED
#define OS_WAYLAND_KEYS_INCLUDED
#pragma once

#include "os/keys.h"

#include <xkbcommon/xkbcommon.h>

namespace os {

KeyScancode wl_keysym_to_scancode(xkb_keysym_t keysym);
int wl_get_unicode_from_scancode(KeyScancode scancode);

} // namespace os

#endif
