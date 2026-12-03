// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/cursor.h"

#include <cstring>
#include <numeric>

namespace os {

bool CursorWayland::scaled(wl_shm* shm, const uint32_t scale120, Scaled& out)
{
  if (!m_buffer.buffer() || scale120 == 0)
    return false;

  // A length in buffer pixels is a whole number of surface pixels
  // when it's a multiple of "step" (e.g. 5 for 1.25 = 150/120).
  const int step = int(scale120 / std::gcd(scale120, 120u));
  if (step > 64)
    return false;

  if (m_paddedScale120 != scale120) {
    m_padded.destroy();
    m_paddedScale120 = 0;

    // Padding before the image so the hotspot is on a multiple of
    // "step", and after it so the size is a multiple of "step".
    const gfx::Size size = m_buffer.size();
    const int ox = (step - m_hotspot.x % step) % step;
    const int oy = (step - m_hotspot.y % step) % step;
    const int w = (ox + size.w + step - 1) / step * step;
    const int h = (oy + size.h + step - 1) / step * step;
    if (!m_padded.create(shm, gfx::Size(w, h), m_buffer.format()))
      return false;

    std::memset(m_padded.data(), 0, size_t(m_padded.stride()) * h);
    for (int y = 0; y < size.h; ++y) {
      std::memcpy(m_padded.data() + size_t(oy + y) * m_padded.stride() + ox * 4,
                  m_buffer.data() + size_t(y) * m_buffer.stride(),
                  size_t(size.w) * 4);
    }
    m_paddedHotspot = gfx::Point(m_hotspot.x + ox, m_hotspot.y + oy);
    m_paddedScale120 = scale120;
  }

  out.buffer = &m_padded;
  out.logicalSize = gfx::Size(int(m_padded.size().w * 120 / scale120),
                              int(m_padded.size().h * 120 / scale120));
  out.logicalHotspot = gfx::Point(int(m_paddedHotspot.x * 120 / scale120),
                                  int(m_paddedHotspot.y * 120 / scale120));
  return true;
}

} // namespace os
