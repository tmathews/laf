// LAF Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef DLGS_PICK_COLOR_H_INCLUDED
#define DLGS_PICK_COLOR_H_INCLUDED
#pragma once

#include <cstdint>

namespace dlgs {

// Asks the user to pick a color from anywhere on the screen with the
// xdg-desktop-portal Screenshot.PickColor method (the compositor shows
// its own picker). Returns false if it was canceled or there is no
// portal. Only available when laf-dlgs uses the portal
// (LAF_LINUX_BACKEND=wayland).
//
// windowNative is the wl_surface* of the parent window.
bool pick_color_from_screen(void* windowNative, uint8_t& r, uint8_t& g, uint8_t& b);

} // namespace dlgs

#endif
