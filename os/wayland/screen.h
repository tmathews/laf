// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_SCREEN_H
#define OS_WAYLAND_SCREEN_H
#pragma once

#include "gfx/color_space.h"
#include "os/screen.h"
#include "os/system.h"
#include "os/wayland/wayland.h"

namespace os {

// A wl_output. Wayland doesn't tell clients where outputs are, so
// all screens have their origin at (0, 0), and the work area is the
// whole output (there is no protocol to know about panels).
class ScreenWayland : public Screen {
public:
  // A null output creates a dummy screen (e.g. when the compositor
  // didn't advertise any output).
  // "origin" is the origin of the screen in the virtual screen space
  // of a top-level window (see WindowWayland).
  ScreenWayland(const OutputWayland* output, bool primary, const gfx::Point& origin = {})
    : m_isPrimary(primary)
    , m_handle(output ? output->output : nullptr)
  {
    if (output)
      m_scaleFactor = output->scaleFactor();
    if (output && output->width > 0 && output->height > 0)
      m_bounds = gfx::Rect(0, 0, output->width, output->height);
    else
      m_bounds = gfx::Rect(0, 0, 1920, 1080);
    m_bounds.offset(origin);
  }

  bool isPrimary() const override { return m_isPrimary; }
  gfx::Rect bounds() const override { return m_bounds; }
  gfx::Rect workarea() const override { return m_bounds; }
  os::ColorSpaceRef colorSpace() const override
  {
    // TODO Use the color-management-v1 protocol
    return System::instance()->makeColorSpace(gfx::ColorSpace::MakeSRGB());
  }
  double scaleFactor() const override { return m_scaleFactor; }
  void* nativeHandle() const override { return m_handle; }

private:
  bool m_isPrimary;
  void* m_handle;
  gfx::Rect m_bounds;
  double m_scaleFactor = 1.0;
};

} // namespace os

#endif
