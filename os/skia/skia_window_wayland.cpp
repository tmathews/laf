// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/skia/skia_window_wayland.h"

#include "base/log.h"

#include "os/skia/skia_surface.h"

#include "include/core/SkBitmap.h"
#include "include/core/SkCanvas.h"
#include "include/core/SkImage.h"

#if LAF_WAYLAND_VULKAN
  #include "os/skia/skia_color_space.h"
  #include "os/wayland/vulkan.h"
  #include "os/wayland/wayland.h"

  #include "include/core/SkSurface.h"
  #include "include/gpu/GrDirectContext.h"
  #include "include/gpu/ganesh/SkSurfaceGanesh.h"
#endif

namespace os {

SkiaWindowWayland::SkiaWindowWayland(const WindowSpec& spec) : Base(spec)
{
  initColorSpace();
}

SkiaWindowWayland::~SkiaWindowWayland()
{
#if LAF_WAYLAND_VULKAN
  // The swapchain must be destroyed before the wl_surface.
  disableVulkan();
#endif
}

#if LAF_WAYLAND_VULKAN

Surface* SkiaWindowWayland::surface()
{
  return (m_vkActive ? m_vkSurface.get() : Base::surface());
}

GrDirectContext* SkiaWindowWayland::sk_grCtx() const
{
  if (m_vkActive && m_device)
    return m_device->grCtx();
  return Base::sk_grCtx();
}

void SkiaWindowWayland::setGpuAcceleration(const bool state)
{
  Base::setGpuAcceleration(state);
  if (state)
    enableVulkan();
  else {
    disableVulkan();
    VulkanDevice::destroyUnused();
  }
}

bool SkiaWindowWayland::enableVulkan()
{
  if (m_vkActive)
    return true;

  Wayland* wl = Wayland::instance();
  VulkanDevice* dev = (wl ? VulkanDevice::forDrmDevice(wl->display(), wl->preferredGpu()) :
                            nullptr);
  if (!dev || !startVulkan(dev))
    return false;

  setExternalPresenter(true);

  // Repaint everything in the new surface
  Event ev;
  ev.setType(Event::ResizeWindow);
  ev.setWindow(AddRef(this));
  queue_event(ev);
  return true;
}

void SkiaWindowWayland::disableVulkan()
{
  if (!m_vkActive && !m_swapchain)
    return;
  stopVulkan();
  setExternalPresenter(false);
}

// Creates the swapchain and our GPU surface on the given device.
bool SkiaWindowWayland::startVulkan(VulkanDevice* device)
{
  Wayland* wl = Wayland::instance();
  m_device = device;
  m_device->addUser();
  m_swapchain = std::make_unique<VulkanSwapchain>(m_device, wl->display(), wlSurface());
  const bool validSwapchain = m_swapchain->isValid();
  m_vkActive = validSwapchain && createVulkanSurface();
  if (!m_vkActive) {
    LOG(ERROR,
        "VK: Cannot start Vulkan on this window (%s)\n",
        validSwapchain ? "cannot create the GPU surface" : "invalid swapchain");
    stopVulkan();
    return false;
  }
  return true;
}

void SkiaWindowWayland::stopVulkan()
{
  m_vkActive = false;
  m_vkSurface.reset();
  m_vkSkSurface.reset();
  m_swapchain.reset();
  if (m_device) {
    m_device->releaseUser();
    m_device = nullptr;
  }
}

void SkiaWindowWayland::onGpuChanged(const dev_t gpu)
{
  if (!m_vkActive || !m_device || m_device->isDrmDevice(gpu))
    return;

  Wayland* wl = Wayland::instance();
  VulkanDevice* newDevice = VulkanDevice::forDrmDevice(wl->display(), gpu);
  if (!newDevice || newDevice == m_device)
    return;

  // Move to the new GPU: the contents of our GPU surface are lost (we
  // repaint everything), and the textures cached by SkiaSurfaces are
  // uploaded again (they're checked with SkImage::isValid(ctx)).
  VulkanDevice* oldDevice = m_device;
  stopVulkan();
  if (!startVulkan(newDevice)) {
    LOG(ERROR, "VK: Cannot render on the new GPU, going back\n");
    if (!startVulkan(oldDevice)) {
      setExternalPresenter(false);
      Base::onResize(clientSize());
      return;
    }
  }

  Event ev;
  ev.setType(Event::ResizeWindow);
  ev.setWindow(AddRef(this));
  queue_event(ev);
}

bool SkiaWindowWayland::createVulkanSurface()
{
  if (!m_device)
    return false;

  const gfx::Size sz = clientSize();
  const int w = std::max(1, sz.w / scale());
  const int h = std::max(1, sz.h / scale());

  sk_sp<SkColorSpace> cs;
  if (auto osCs = colorSpace())
    cs = static_cast<SkiaColorSpace*>(osCs.get())->skColorSpace();

  const SkImageInfo info = SkImageInfo::MakeN32Premul(w, h, cs);
  m_vkSkSurface = SkSurfaces::RenderTarget(m_device->grCtx(), skgpu::Budgeted::kNo, info);
  if (!m_vkSkSurface)
    return false;
  m_vkSurface = make_ref<SkiaSurface>(m_vkSkSurface);
  return true;
}

void SkiaWindowWayland::onResize(const gfx::Size& sz)
{
  if (m_vkActive && !createVulkanSurface())
    disableVulkan();
  Base::onResize(sz);
}

void SkiaWindowWayland::invalidateRegion(const gfx::Region& rgn)
{
  // With Vulkan the whole surface is presented in swapBuffers()
  if (!m_vkActive)
    Base::invalidateRegion(rgn);
}

void SkiaWindowWayland::swapBuffers()
{
  if (!m_vkActive || !m_swapchain || !m_vkSkSurface) {
    Base::swapBuffers();
    return;
  }
  prepareExternalCommit();
  if (!m_swapchain->present(m_vkSkSurface.get(), scale(), clientSize(), isTransparent())) {
    // Go back to wl_shm if the swapchain cannot be used
    LOG(ERROR, "VK: Presentation failed, using wl_shm\n");
    disableVulkan();
    Base::onResize(clientSize());
  }
}

#endif // LAF_WAYLAND_VULKAN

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
