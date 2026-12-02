// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_SKIA_SKIA_WINDOW_WAYLAND_INCLUDED
#define OS_SKIA_SKIA_WINDOW_WAYLAND_INCLUDED
#pragma once

#include "base/disable_copying.h"
#include "os/skia/skia_window_base.h"
#include "os/wayland/window.h"

#include <string>

namespace os {

class SkiaWindowWayland : public SkiaWindowBase<WindowWayland> {
public:
  SkiaWindowWayland(const WindowSpec& spec);

  std::string getLayout() override { return ""; }
  void setLayout(const std::string& layout) override {}

private:
  void onPaint(uint8_t* pixels,
               int stride,
               const gfx::Size& bufferSize,
               const gfx::Rect& rc) override;

  DISABLE_COPYING(SkiaWindowWayland);
};

} // namespace os

#endif
