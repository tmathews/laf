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

#include <memory>
#include <string>

#if LAF_WAYLAND_VULKAN
  #include "include/core/SkRefCnt.h"
class SkSurface;
#endif

namespace os {

class SkiaWindowWayland : public SkiaWindowBase<WindowWayland> {
public:
  SkiaWindowWayland(const WindowSpec& spec);
  ~SkiaWindowWayland();

#if LAF_WAYLAND_VULKAN
  // GPU acceleration with Vulkan: Skia draws in a GPU surface that is
  // presented with a Vulkan swapchain.
  Surface* surface() override;
  bool gpuAcceleration() const override { return m_vkActive; }
  void setGpuAcceleration(bool state) override;
  void swapBuffers() override;
  void invalidateRegion(const gfx::Region& rgn) override;
  GrDirectContext* sk_grCtx() const override;
  void onGpuChanged(dev_t gpu) override;
#endif

  std::string getLayout() override { return ""; }
  void setLayout(const std::string& layout) override {}

private:
  void onPaint(uint8_t* pixels,
               int stride,
               const gfx::Size& bufferSize,
               const gfx::Rect& rc) override;

#if LAF_WAYLAND_VULKAN
  void onResize(const gfx::Size& sz) override;
  bool enableVulkan();
  void disableVulkan();
  bool createVulkanSurface();

  bool startVulkan(class VulkanDevice* device);
  void stopVulkan();

  class VulkanDevice* m_device = nullptr;
  std::unique_ptr<class VulkanSwapchain> m_swapchain;
  sk_sp<SkSurface> m_vkSkSurface;
  Ref<SkiaSurface> m_vkSurface;
  bool m_vkActive = false;
#endif

  DISABLE_COPYING(SkiaWindowWayland);
};

} // namespace os

#endif
