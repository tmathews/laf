// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_SYSTEM_H
#define OS_WAYLAND_SYSTEM_H
#pragma once

#include "os/common/system.h"
#include "os/wayland/keys.h"
#include "os/wayland/screen.h"
#include "os/wayland/wayland.h"

namespace os {

class SystemWayland : public CommonSystem {
public:
  ~SystemWayland();

  bool isKeyPressed(KeyScancode scancode) override
  {
    Wayland* wl = Wayland::instance();
    return (wl ? wl->isKeyPressed(scancode) : false);
  }

  KeyModifiers keyModifiers() override
  {
    Wayland* wl = Wayland::instance();
    return (wl ? wl->keyModifiers() : kKeyNoneModifier);
  }

  void resetKeyPressed() override {}

  int getUnicodeFromScancode(KeyScancode scancode) override
  {
    return wl_get_unicode_from_scancode(scancode);
  }

  CursorRef makeCursor(const Surface* surface, const gfx::Point& focus, int scale) override;

  // Wayland clients don't know where the pointer is outside their
  // windows: this is the last position inside one of our windows
  // (which have their origin at 0,0). Prefer mouse event positions.
  gfx::Point mousePosition() const override
  {
    Wayland* wl = Wayland::instance();
    return (wl ? wl->pointerPosition() : gfx::Point(0, 0));
  }
  void setMousePosition(const gfx::Point& screenPosition) override {}

  // Reading pixels from the screen requires the
  // xdg-desktop-portal Screenshot/PickColor portal (TODO).
  gfx::Color getColorFromScreen(const gfx::Point& screenPosition) const override
  {
    return gfx::ColorNone;
  }

  ScreenRef primaryScreen() override;
  void listScreens(ScreenList& list) override;
};

} // namespace os

#endif
