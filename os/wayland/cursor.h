// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_CURSOR_INCLUDED
#define OS_WAYLAND_CURSOR_INCLUDED
#pragma once

#include "gfx/point.h"
#include "gfx/size.h"
#include "os/cursor.h"
#include "os/wayland/shm_buffer.h"

#include <cstdint>

namespace os {

// A custom cursor made from a laf surface. The pixels are stored in
// a shared memory buffer at the given size in buffer pixels.
class CursorWayland : public Cursor {
public:
  ShmBuffer& buffer() { return m_buffer; }
  const gfx::Point& hotspot() const { return m_hotspot; }
  void setHotspot(const gfx::Point& hotspot) { m_hotspot = hotspot; }

  // A non-null handle (laf code uses nullptr for a hidden cursor).
  void* nativeHandle() override { return this; }

  // For a fractional scale (in 120ths): the image padded with
  // transparent pixels so its size and hotspot divided by the scale
  // are whole surface pixels, then the compositor shows it 1:1 on
  // the output (without resampling, which makes it blurry). Returns
  // nullptr if that would need too much padding.
  struct Scaled {
    ShmBuffer* buffer;
    gfx::Size logicalSize; // Viewport destination
    gfx::Point logicalHotspot;
  };
  bool scaled(wl_shm* shm, uint32_t scale120, Scaled& out);

private:
  ShmBuffer m_buffer;
  gfx::Point m_hotspot;
  ShmBuffer m_padded;
  uint32_t m_paddedScale120 = 0;
  gfx::Point m_paddedHotspot;
};

} // namespace os

#endif
