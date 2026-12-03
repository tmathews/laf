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
#include <sys/types.h>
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

class VulkanPipelineCache;

// A Vulkan device on one GPU and the Skia GrDirectContext created on
// it. Each device has its own VkInstance that loads only the driver of
// its GPU (VK_LOADER_DRIVERS_SELECT), so when a device is destroyed we
// don't keep any other GPU open (e.g. an external GPU that the user
// wants to disconnect).
class VulkanDevice {
public:
  // Returns the device for the GPU with the given DRM device number
  // (primary or render node), creating it if needed. With drmDevice=0
  // (unknown) an integrated GPU is preferred. Returns nullptr if Vulkan
  // isn't available for that GPU.
  static VulkanDevice* forDrmDevice(wl_display* display, dev_t drmDevice);

  // Destroys the devices that aren't used by any window.
  static void destroyUnused();
  static void destroyAll();

  ~VulkanDevice();

  void addUser() { ++m_users; }
  void releaseUser() { --m_users; }

  // Returns true if this device is the GPU with the given DRM device
  // number.
  bool isDrmDevice(dev_t dev) const;

  VkInstance instance() const { return m_instance; }
  VkPhysicalDevice physicalDevice() const { return m_physicalDevice; }
  VkDevice device() const { return m_device; }
  VkQueue queue() const { return m_queue; }
  uint32_t queueFamily() const { return m_queueFamily; }
  GrDirectContext* grCtx() const { return m_grCtx.get(); }

private:
  VulkanDevice() = default;
  bool init(wl_display* display, dev_t drmDevice, bool selectDriver);

  int m_users = 0;
  bool m_hasDrmProps = false;
  dev_t m_primaryNode = 0;
  dev_t m_renderNode = 0;

  VkInstance m_instance = VK_NULL_HANDLE;
  VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
  VkDevice m_device = VK_NULL_HANDLE;
  VkQueue m_queue = VK_NULL_HANDLE;
  uint32_t m_queueFamily = 0;
  uint32_t m_apiVersion = VK_API_VERSION_1_1;
  std::unique_ptr<skgpu::VulkanExtensions> m_extensions;
  VkPhysicalDeviceFeatures m_features = {};
  // Must outlive m_grCtx (Skia keeps a pointer to it)
  std::unique_ptr<VulkanPipelineCache> m_pipelineCache;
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
