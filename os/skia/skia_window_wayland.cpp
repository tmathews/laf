// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/skia/skia_window_wayland.h"

#include "os/skia/skia_surface.h"

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkImage.h"

namespace os {

SkiaWindowWayland::SkiaWindowWayland(const WindowSpec& spec) : Base(spec)
{
  initColorSpace();
}

void SkiaWindowWayland::onPaint(uint8_t* pixels,
                                const int stride,
                                const gfx::Size& bufferSize,
                                const gfx::Rect& rc)
{
  auto* surface = static_cast<SkiaSurface*>(this->surface());
  if (!surface)
    return;

  const SkBitmap& bitmap = surface->bitmap();
  if (bitmap.drawsNothing())
    return;

  // wl_shm (A|X)RGB8888 is BGRA in memory on little-endian machines.
  const SkImageInfo info = SkImageInfo::Make(
    bufferSize.w,
    bufferSize.h,
    kBGRA_8888_SkColorType,
    isTransparent() ? kPremul_SkAlphaType : kOpaque_SkAlphaType);
  SkBitmap dst;
  if (!dst.installPixels(info, pixels, size_t(stride)))
    return;

  // Copy the window surface to the buffer, scaling it up by scale()
  // with nearest neighbor sampling.
  const SkScalar scale = SkScalar(this->scale());
  const SkRect srcRect = SkRect::MakeXYWH(SkScalar(rc.x) / scale,
                                          SkScalar(rc.y) / scale,
                                          SkScalar(rc.w) / scale,
                                          SkScalar(rc.h) / scale);
  const SkRect dstRect = SkRect::MakeXYWH(rc.x, rc.y, rc.w, rc.h);

  SkPaint paint;
  paint.setBlendMode(SkBlendMode::kSrc);

  SkCanvas canvas(dst);
  canvas.clipRect(dstRect);
  canvas.drawImageRect(SkImages::RasterFromPixmap(bitmap.pixmap(), nullptr, nullptr),
                       srcRect,
                       dstRect,
                       SkSamplingOptions(),
                       &paint,
                       SkCanvas::kStrict_SrcRectConstraint);
}

} // namespace os
