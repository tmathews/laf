// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_CURSOR_INCLUDED
#define OS_WAYLAND_CURSOR_INCLUDED
#pragma once

#include "gfx/point.h"
#include "os/cursor.h"
#include "os/wayland/shm_buffer.h"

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

private:
  ShmBuffer m_buffer;
  gfx::Point m_hotspot;
};

} // namespace os

#endif
