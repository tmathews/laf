// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_SHM_BUFFER_INCLUDED
#define OS_WAYLAND_SHM_BUFFER_INCLUDED
#pragma once

#include "gfx/region.h"
#include "gfx/size.h"

#include <cstdint>
#include <functional>

struct wl_buffer;
struct wl_shm;

namespace os {

// A wl_buffer backed by shared memory (memfd). Used to hand CPU-drawn
// pixels to the compositor, for windows and custom cursors.
class ShmBuffer {
public:
  // Creates a buffer of the given size in pixels. "format" is a
  // wl_shm format (WL_SHM_FORMAT_ARGB8888 or XRGB8888); both are 32
  // bits per pixel. Returns false if the shared memory couldn't be
  // allocated.
  bool create(wl_shm* shm, const gfx::Size& size, uint32_t format);
  void destroy();

  ShmBuffer() = default;
  ~ShmBuffer() { destroy(); }
  ShmBuffer(const ShmBuffer&) = delete;
  ShmBuffer& operator=(const ShmBuffer&) = delete;

  wl_buffer* buffer() const { return m_buffer; }
  uint8_t* data() const { return m_data; }
  int stride() const { return m_stride; }
  const gfx::Size& size() const { return m_size; }
  uint32_t format() const { return m_format; }

  // True while the compositor may still read the buffer (between a
  // commit and the wl_buffer.release event).
  bool busy = false;

  // Area of the buffer that doesn't contain the latest pixels yet.
  gfx::Region stale;

  // Called when the compositor releases the buffer.
  std::function<void()> onRelease;

  static void handleRelease(void* data, wl_buffer* buffer);

private:
  wl_buffer* m_buffer = nullptr;
  uint8_t* m_data = nullptr;
  size_t m_bytes = 0;
  int m_stride = 0;
  gfx::Size m_size;
  uint32_t m_format = 0;
};

} // namespace os

#endif
