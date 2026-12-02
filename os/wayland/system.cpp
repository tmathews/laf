// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/system.h"

#include "base/debug.h"
#include "os/surface.h"
#include "os/surface_format.h"
#include "os/wayland/cursor.h"

#include <wayland-client.h>

#include <algorithm>

namespace os {

SystemWayland::~SystemWayland()
{
  destroyInstance();
}

CursorRef SystemWayland::makeCursor(const Surface* surface,
                                    const gfx::Point& focus,
                                    const int scale)
{
  ASSERT(surface);
  Wayland* wl = Wayland::connect();
  if (!wl || !surface)
    return nullptr;

  SurfaceFormatData format;
  surface->getFormat(&format);
  if (format.bitsPerPixel != 32)
    return nullptr;

  const int w = scale * surface->width();
  const int h = scale * surface->height();

  auto cursor = make_ref<CursorWayland>();
  if (!cursor->buffer().create(wl->shm(), gfx::Size(w, h), WL_SHM_FORMAT_ARGB8888))
    return nullptr;

  // Convert to premultiplied ARGB8888 (native endian), scaling with
  // nearest neighbor.
  auto* dst = reinterpret_cast<uint32_t*>(cursor->buffer().data());
  for (int y = 0; y < h; ++y) {
    const auto* src = reinterpret_cast<const uint32_t*>(surface->getData(0, y / scale));
    for (int x = 0; x < w; ++x, ++dst) {
      const uint32_t c = src[x / scale];
      const uint32_t a = (c & format.alphaMask) >> format.alphaShift;
      uint32_t r = (c & format.redMask) >> format.redShift;
      uint32_t g = (c & format.greenMask) >> format.greenShift;
      uint32_t b = (c & format.blueMask) >> format.blueShift;
      if (format.pixelAlpha == PixelAlpha::kStraight) {
        r = r * a / 255;
        g = g * a / 255;
        b = b * a / 255;
      }
      *dst = (a << 24) | (r << 16) | (g << 8) | b;
    }
  }

  cursor->setHotspot(gfx::Point(std::clamp(scale * focus.x + scale / 2, 0, w - 1),
                                std::clamp(scale * focus.y + scale / 2, 0, h - 1)));
  return cursor;
}

ScreenRef SystemWayland::primaryScreen()
{
  Wayland* wl = Wayland::connect();
  if (wl && !wl->outputs().empty())
    return make_ref<ScreenWayland>(wl->outputs().front().get(), true);
  return make_ref<ScreenWayland>(nullptr, true);
}

void SystemWayland::listScreens(ScreenList& list)
{
  Wayland* wl = Wayland::connect();
  if (wl && !wl->outputs().empty()) {
    const auto& outputs = wl->outputs();
    for (size_t i = 0; i < outputs.size(); ++i)
      list.push_back(make_ref<ScreenWayland>(outputs[i].get(), i == 0));

    // A copy of the screens in the virtual space of each extra
    // top-level window, so apps that keep windows inside the screens
    // don't move their popups out of their top-level.
    for (const gfx::Point& origin : wl->virtualOrigins()) {
      for (const auto& out : outputs)
        list.push_back(make_ref<ScreenWayland>(out.get(), false, origin));
    }
  }
  else {
    list.push_back(make_ref<ScreenWayland>(nullptr, true));
  }
}

SystemRef System::makeWayland()
{
  return make_ref<SystemWayland>();
}

} // namespace os
