// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

// Default decoders of images dropped from other apps (os/dnd.h).
// Windows and macOS use the system codecs; here Skia's codecs.

#include "os/dnd.h"
#include "os/skia/skia_surface.h"

namespace os {

SurfaceRef default_decode_png(const uint8_t* buf, const uint32_t len)
{
  return SkiaSurface::decodeSurface(buf, len);
}

SurfaceRef default_decode_jpg(const uint8_t* buf, const uint32_t len)
{
  return SkiaSurface::decodeSurface(buf, len);
}

SurfaceRef default_decode_bmp(const uint8_t* buf, const uint32_t len)
{
  return SkiaSurface::decodeSurface(buf, len);
}

SurfaceRef default_decode_gif(const uint8_t* buf, const uint32_t len)
{
  return SkiaSurface::decodeSurface(buf, len);
}

} // namespace os
