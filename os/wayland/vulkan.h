// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_VULKAN_INCLUDED
#define OS_WAYLAND_VULKAN_INCLUDED
#pragma once

#include "gfx/size.h"

#include "include/core/SkRefCnt.h"

#include <vulkan/vulkan.h>

#include <memory>
#include <vector>

class GrDirectContext;
class SkColorSpace;
class SkSurface;
struct wl_display;
struct wl_surface;

namespace skgpu {
class VulkanExtensions;
}

namespace os {

// Vulkan instance/device shared by all windows, and the Skia
// GrDirectContext created on it.
class VulkanDevice {
public:
  // Returns the shared device, creating it the first time. Returns
  // nullptr if Vulkan isn't available (no loader, no device that can
  // present to Wayland, etc.).
  static VulkanDevice* get(wl_display* display);
  static void destroy();

  ~VulkanDevice();

  VkInstance instance() const { return m_instance; }
  VkPhysicalDevice physicalDevice() const { return m_physicalDevice; }
  VkDevice device() const { return m_device; }
  VkQueue queue() const { return m_queue; }
  uint32_t queueFamily() const { return m_queueFamily; }
  GrDirectContext* grCtx() const { return m_grCtx.get(); }

private:
  VulkanDevice() = default;
  bool init(wl_display* display);

  VkInstance m_instance = VK_NULL_HANDLE;
  VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
  VkDevice m_device = VK_NULL_HANDLE;
  VkQueue m_queue = VK_NULL_HANDLE;
  uint32_t m_queueFamily = 0;
  uint32_t m_apiVersion = VK_API_VERSION_1_1;
  std::unique_ptr<skgpu::VulkanExtensions> m_extensions;
  VkPhysicalDeviceFeatures m_features = {};
  sk_sp<GrDirectContext> m_grCtx;
};

// Swapchain of a wl_surface. present() copies a Skia surface
// (scaled with nearest neighbor) to the next swapchain image.
class VulkanSwapchain {
public:
  VulkanSwapchain(VulkanDevice* device, wl_display* display, wl_surface* surface);
  ~VulkanSwapchain();

  bool isValid() const { return m_surface != VK_NULL_HANDLE; }

  // Presents "src" scaled by "scale" in a swapchain of the given size
  // (buffer pixels). The swapchain is re-created when the size
  // changes.
  bool present(SkSurface* src, int scale, const gfx::Size& size, bool transparent);

private:
  bool createSwapchain(const gfx::Size& size, bool transparent);
  void destroySwapchain();

  VulkanDevice* m_device;
  VkSurfaceKHR m_surface = VK_NULL_HANDLE;
  VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
  VkFormat m_format = VK_FORMAT_B8G8R8A8_UNORM;
  gfx::Size m_size;
  bool m_transparent = false;
  std::vector<VkImage> m_images;
  std::vector<sk_sp<SkSurface>> m_surfaces;
  std::vector<VkSemaphore> m_acquireSemaphores; // One more than images
  std::vector<VkSemaphore> m_renderSemaphores;  // One per image
  size_t m_frame = 0;
};

} // namespace os

#endif
