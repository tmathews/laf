// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/vulkan.h"
#include "os/wayland/vulkan_cache.h"

#include "include/gpu/GrContextOptions.h"

#include "base/fs.h"
#include "base/log.h"
#include "os/skia/skia_surface.h"

#include "include/core/SkCanvas.h"
#include "include/core/SkColorSpace.h"
#include "include/core/SkSurface.h"
#include "include/gpu/GrBackendSemaphore.h"
#include "include/gpu/GrBackendSurface.h"
#include "include/gpu/GrDirectContext.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/vk/GrVkBackendSemaphore.h"
#include "include/gpu/ganesh/vk/GrVkBackendSurface.h"
#include "include/gpu/ganesh/vk/GrVkDirectContext.h"
#include "include/gpu/vk/GrVkBackendContext.h"
#include "include/gpu/vk/VulkanExtensions.h"

#include <vulkan/vulkan_wayland.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace os {

namespace {

std::vector<std::unique_ptr<VulkanDevice>> g_devices;
std::vector<dev_t> g_failedDevices; // GPUs where Vulkan couldn't be used

PFN_vkVoidFunction get_proc(const char* name, VkInstance instance, VkDevice device)
{
  if (device != VK_NULL_HANDLE)
    return vkGetDeviceProcAddr(device, name);
  return vkGetInstanceProcAddr(instance, name);
}

bool has_extension(const std::vector<VkExtensionProperties>& exts, const char* name)
{
  return std::any_of(exts.begin(), exts.end(), [name](const VkExtensionProperties& e) {
    return std::strcmp(e.extensionName, name) == 0;
  });
}

// Glob of the Vulkan driver manifest (ICD) for the kernel driver of the
// given DRM device, for VK_LOADER_DRIVERS_SELECT. Empty if unknown.
std::string icd_glob_for_drm_device(const dev_t dev)
{
  char path[64];
  std::snprintf(path, sizeof(path), "/sys/dev/char/%u:%u/device/driver", major(dev), minor(dev));
  char target[256];
  const ssize_t n = readlink(path, target, sizeof(target) - 1);
  if (n <= 0)
    return std::string();
  target[n] = 0;
  const char* name = std::strrchr(target, '/');
  name = (name ? name + 1 : target);

  if (std::strcmp(name, "amdgpu") == 0 || std::strcmp(name, "radeon") == 0)
    return "*radeon*";
  if (std::strcmp(name, "nvidia") == 0)
    return "*nvidia*";
  if (std::strcmp(name, "i915") == 0 || std::strcmp(name, "xe") == 0)
    return "*intel*";
  if (std::strcmp(name, "nouveau") == 0)
    return "*nouveau*";
  if (std::strcmp(name, "virtio-pci") == 0 || std::strcmp(name, "virtio_gpu") == 0)
    return "*virtio*";
  return std::string();
}

// Sets an environment variable while the object exists.
class ScopedEnv {
public:
  ScopedEnv(const char* name, const std::string& value) : m_name(name)
  {
    if (const char* old = std::getenv(name)) {
      m_hadValue = true;
      m_oldValue = old;
    }
    if (!value.empty())
      setenv(name, value.c_str(), 1);
  }
  ~ScopedEnv()
  {
    if (m_hadValue)
      setenv(m_name, m_oldValue.c_str(), 1);
    else
      unsetenv(m_name);
  }

private:
  const char* m_name;
  bool m_hadValue = false;
  std::string m_oldValue;
};

} // anonymous namespace

// static
VulkanDevice* VulkanDevice::forDrmDevice(wl_display* display, const dev_t drmDevice)
{
  // Reuse an existing device for this GPU
  for (auto& dev : g_devices) {
    if (drmDevice == 0 || dev->isDrmDevice(drmDevice))
      return dev.get();
  }
  if (!display ||
      std::find(g_failedDevices.begin(), g_failedDevices.end(), drmDevice) != g_failedDevices.end())
    return nullptr;

  // Load only the driver of the requested GPU; if that fails (unknown
  // driver, missing manifest), load all of them.
  for (const bool selectDriver : { true, false }) {
    if (selectDriver && (drmDevice == 0 || icd_glob_for_drm_device(drmDevice).empty()))
      continue;
    auto dev = std::unique_ptr<VulkanDevice>(new VulkanDevice);
    if (dev->init(display, drmDevice, selectDriver)) {
      g_devices.push_back(std::move(dev));
      return g_devices.back().get();
    }
  }
  g_failedDevices.push_back(drmDevice);
  return nullptr;
}

// static
void VulkanDevice::destroyUnused()
{
  g_devices.erase(std::remove_if(g_devices.begin(),
                                 g_devices.end(),
                                 [](const auto& dev) { return dev->m_users <= 0; }),
                  g_devices.end());
}

// static
void VulkanDevice::destroyAll()
{
  g_devices.clear();
}

bool VulkanDevice::isDrmDevice(const dev_t dev) const
{
  return (m_hasDrmProps && dev != 0 && (dev == m_primaryNode || dev == m_renderNode));
}

VulkanDevice::~VulkanDevice()
{
  if (m_grCtx) {
    // Textures cached by surfaces (e.g. after moving the window to
    // another GPU) keep this context alive; the context must be
    // destroyed before the device (it frees its memory on it).
    const int textures = SkiaSurface::releaseTextures(m_grCtx.get());
    LOG(INFO, "VK: Released %d cached textures with the GPU context\n", textures);
    if (m_pipelineCache) {
      m_grCtx->storeVkPipelineCacheData();
      m_pipelineCache->save();
    }
    if (!m_grCtx->unique()) {
      // Something else still uses the context: keep the device (leak
      // it) instead of crashing when the context is destroyed.
      LOG(ERROR, "VK: The GPU context is still in use, keeping its device\n");
      (void)m_grCtx.release();
      (void)m_pipelineCache.release();
      return;
    }
    m_grCtx->releaseResourcesAndAbandonContext();
    m_grCtx.reset();
  }
  if (m_device) {
    vkDeviceWaitIdle(m_device);
    vkDestroyDevice(m_device, nullptr);
  }
  if (m_instance)
    vkDestroyInstance(m_instance, nullptr);
}

bool VulkanDevice::init(wl_display* display, const dev_t drmDevice, const bool selectDriver)
{
  ScopedEnv drivers("VK_LOADER_DRIVERS_SELECT",
                    selectDriver ? icd_glob_for_drm_device(drmDevice) : std::string());

  // Instance
  uint32_t loaderVersion = VK_API_VERSION_1_0;
  auto enumVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
    vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
  if (enumVersion)
    enumVersion(&loaderVersion);
  m_apiVersion = std::min<uint32_t>(loaderVersion, VK_API_VERSION_1_1);

  uint32_t n = 0;
  vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
  std::vector<VkExtensionProperties> instanceExts(n);
  vkEnumerateInstanceExtensionProperties(nullptr, &n, instanceExts.data());
  if (!has_extension(instanceExts, VK_KHR_SURFACE_EXTENSION_NAME) ||
      !has_extension(instanceExts, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME)) {
    LOG(ERROR, "VK: The Vulkan loader doesn't support Wayland surfaces\n");
    return false;
  }
  std::vector<const char*> instanceExtNames = { VK_KHR_SURFACE_EXTENSION_NAME,
                                                VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME };

  VkApplicationInfo app = {};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "laf";
  app.pEngineName = "laf";
  app.apiVersion = m_apiVersion;

  VkInstanceCreateInfo ici = {};
  ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ici.pApplicationInfo = &app;
  ici.enabledExtensionCount = uint32_t(instanceExtNames.size());
  ici.ppEnabledExtensionNames = instanceExtNames.data();
  if (vkCreateInstance(&ici, nullptr, &m_instance) != VK_SUCCESS) {
    LOG(ERROR, "VK: Cannot create a Vulkan instance\n");
    m_instance = VK_NULL_HANDLE;
    return false;
  }

  // Physical device: one that can present to Wayland. We prefer an
  // integrated GPU (usually the one the compositor uses, so there are
  // no copies between GPUs). LAF_VULKAN_DEVICE=<index> overrides it.
  vkEnumeratePhysicalDevices(m_instance, &n, nullptr);
  std::vector<VkPhysicalDevice> devices(n);
  vkEnumeratePhysicalDevices(m_instance, &n, devices.data());

  int forced = -1;
  if (const char* env = std::getenv("LAF_VULKAN_DEVICE"))
    forced = std::atoi(env);

  // DRM device numbers of a physical device (VK_EXT_physical_device_drm)
  auto get_drm_nodes = [](VkPhysicalDevice pd, dev_t& primary, dev_t& render) -> bool {
    uint32_t count = 0;
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> exts(count);
    vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, exts.data());
    if (!has_extension(exts, VK_EXT_PHYSICAL_DEVICE_DRM_EXTENSION_NAME))
      return false;

    VkPhysicalDeviceDrmPropertiesEXT drm = {};
    drm.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRM_PROPERTIES_EXT;
    VkPhysicalDeviceProperties2 props2 = {};
    props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props2.pNext = &drm;
    vkGetPhysicalDeviceProperties2(pd, &props2);
    primary = (drm.hasPrimary ? makedev(drm.primaryMajor, drm.primaryMinor) : 0);
    render = (drm.hasRender ? makedev(drm.renderMajor, drm.renderMinor) : 0);
    return true;
  };

  int bestScore = -1;
  for (size_t i = 0; i < devices.size(); ++i) {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(devices[i], &props);
    if (props.apiVersion < m_apiVersion)
      continue;

    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &nq, nullptr);
    std::vector<VkQueueFamilyProperties> families(nq);
    vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &nq, families.data());

    for (uint32_t q = 0; q < nq; ++q) {
      if (!(families[q].queueFlags & VK_QUEUE_GRAPHICS_BIT) ||
          !vkGetPhysicalDeviceWaylandPresentationSupportKHR(devices[i], q, display))
        continue;

      dev_t primary = 0, render = 0;
      const bool hasDrm = get_drm_nodes(devices[i], primary, render);

      int score = 1;
      if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
        score = 3;
      else if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
        score = 2;
      // The GPU asked by the compositor wins
      if (drmDevice != 0 && hasDrm && (drmDevice == primary || drmDevice == render))
        score = 50;
      if (forced >= 0)
        score = (int(i) == forced ? 100 : 0);

      if (score > bestScore) {
        bestScore = score;
        m_physicalDevice = devices[i];
        m_queueFamily = q;
        m_hasDrmProps = hasDrm;
        m_primaryNode = primary;
        m_renderNode = render;
      }
      break;
    }
  }
  if (!m_physicalDevice) {
    LOG(ERROR, "VK: No Vulkan device can present to Wayland\n");
    return false;
  }
  if (drmDevice != 0 && selectDriver && !isDrmDevice(drmDevice)) {
    LOG(ERROR, "VK: The requested GPU wasn't found with the selected driver\n");
    return false;
  }
  {
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(m_physicalDevice, &props);
    LOG(INFO,
        "VK: Using %s (DRM %u:%u, %s)\n",
        props.deviceName,
        major(m_renderNode),
        minor(m_renderNode),
        selectDriver ? "only its driver loaded" : "all drivers loaded");

    // The pipeline cache is only valid for the same GPU and driver
    // (pipelineCacheUUID changes with driver updates).
    const std::string dir = VulkanPipelineCache::directory();
    if (!dir.empty()) {
      char uuid[2 * VK_UUID_SIZE + 1];
      for (int i = 0; i < VK_UUID_SIZE; ++i)
        std::snprintf(uuid + 2 * i, 3, "%02x", props.pipelineCacheUUID[i]);
      m_pipelineCache = std::make_unique<VulkanPipelineCache>(
        base::join_path(dir, std::string(uuid) + ".cache"));
    }
  }

  // Device
  vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &n, nullptr);
  std::vector<VkExtensionProperties> deviceExts(n);
  vkEnumerateDeviceExtensionProperties(m_physicalDevice, nullptr, &n, deviceExts.data());
  if (!has_extension(deviceExts, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
    return false;
  std::vector<const char*> deviceExtNames = { VK_KHR_SWAPCHAIN_EXTENSION_NAME };

  const float priority = 1.0f;
  VkDeviceQueueCreateInfo qci = {};
  qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  qci.queueFamilyIndex = m_queueFamily;
  qci.queueCount = 1;
  qci.pQueuePriorities = &priority;

  VkDeviceCreateInfo dci = {};
  dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  dci.queueCreateInfoCount = 1;
  dci.pQueueCreateInfos = &qci;
  dci.enabledExtensionCount = uint32_t(deviceExtNames.size());
  dci.ppEnabledExtensionNames = deviceExtNames.data();
  dci.pEnabledFeatures = &m_features;
  if (vkCreateDevice(m_physicalDevice, &dci, nullptr, &m_device) != VK_SUCCESS) {
    LOG(ERROR, "VK: Cannot create the Vulkan device\n");
    m_device = VK_NULL_HANDLE;
    return false;
  }
  vkGetDeviceQueue(m_device, m_queueFamily, 0, &m_queue);

  // Skia context
  m_extensions = std::make_unique<skgpu::VulkanExtensions>();
  m_extensions->init(get_proc,
                     m_instance,
                     m_physicalDevice,
                     uint32_t(instanceExtNames.size()),
                     instanceExtNames.data(),
                     uint32_t(deviceExtNames.size()),
                     deviceExtNames.data());

  GrVkBackendContext backend;
  backend.fInstance = m_instance;
  backend.fPhysicalDevice = m_physicalDevice;
  backend.fDevice = m_device;
  backend.fQueue = m_queue;
  backend.fGraphicsQueueIndex = m_queueFamily;
  backend.fMaxAPIVersion = m_apiVersion;
  backend.fVkExtensions = m_extensions.get();
  backend.fDeviceFeatures = &m_features;
  backend.fGetProc = get_proc;
  GrContextOptions options;
  options.fPersistentCache = m_pipelineCache.get();
  m_grCtx = GrDirectContexts::MakeVulkan(backend, options);
  if (!m_grCtx) {
    LOG(ERROR, "VK: Cannot create the Skia Vulkan context\n");
    return false;
  }
  return true;
}

// ---------------------------------------------------------------------

VulkanSwapchain::VulkanSwapchain(VulkanDevice* device, wl_display* display, wl_surface* surface)
  : m_device(device)
{
  VkWaylandSurfaceCreateInfoKHR sci = {};
  sci.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
  sci.display = display;
  sci.surface = surface;
  if (const VkResult res =
        vkCreateWaylandSurfaceKHR(m_device->instance(), &sci, nullptr, &m_surface);
      res != VK_SUCCESS) {
    LOG(ERROR, "VK: vkCreateWaylandSurfaceKHR failed (%d)\n", int(res));
    m_surface = VK_NULL_HANDLE;
    return;
  }

  VkBool32 supported = VK_FALSE;
  vkGetPhysicalDeviceSurfaceSupportKHR(m_device->physicalDevice(),
                                       m_device->queueFamily(),
                                       m_surface,
                                       &supported);
  if (!supported) {
    LOG(ERROR, "VK: The device cannot present to this surface\n");
    vkDestroySurfaceKHR(m_device->instance(), m_surface, nullptr);
    m_surface = VK_NULL_HANDLE;
  }
}

VulkanSwapchain::~VulkanSwapchain()
{
  destroySwapchain();
  if (m_surface)
    vkDestroySurfaceKHR(m_device->instance(), m_surface, nullptr);
}

void VulkanSwapchain::destroySwapchain()
{
  if (!m_swapchain)
    return;

  vkDeviceWaitIdle(m_device->device());
  m_surfaces.clear();
  for (VkSemaphore s : m_acquireSemaphores)
    vkDestroySemaphore(m_device->device(), s, nullptr);
  for (VkSemaphore s : m_renderSemaphores)
    vkDestroySemaphore(m_device->device(), s, nullptr);
  m_acquireSemaphores.clear();
  m_renderSemaphores.clear();
  m_images.clear();
  vkDestroySwapchainKHR(m_device->device(), m_swapchain, nullptr);
  m_swapchain = VK_NULL_HANDLE;
}

bool VulkanSwapchain::createSwapchain(const gfx::Size& size, const bool transparent)
{
  // Keep the old swapchain to pass it as oldSwapchain (the driver can
  // reuse its resources, which makes resizing faster), but release
  // everything that refers to its images.
  VkSwapchainKHR oldSwapchain = m_swapchain;
  if (oldSwapchain) {
    vkDeviceWaitIdle(m_device->device());
    m_surfaces.clear();
    for (VkSemaphore s : m_acquireSemaphores)
      vkDestroySemaphore(m_device->device(), s, nullptr);
    for (VkSemaphore s : m_renderSemaphores)
      vkDestroySemaphore(m_device->device(), s, nullptr);
    m_acquireSemaphores.clear();
    m_renderSemaphores.clear();
    m_images.clear();
    m_swapchain = VK_NULL_HANDLE;
  }
  struct DestroyOld {
    VkDevice dev;
    VkSwapchainKHR swapchain;
    ~DestroyOld()
    {
      if (swapchain)
        vkDestroySwapchainKHR(dev, swapchain, nullptr);
    }
  } destroyOld{ m_device->device(), oldSwapchain };

  VkPhysicalDevice pd = m_device->physicalDevice();
  VkDevice dev = m_device->device();

  VkSurfaceCapabilitiesKHR caps;
  if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(pd, m_surface, &caps) != VK_SUCCESS)
    return false;

  uint32_t n = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR(pd, m_surface, &n, nullptr);
  std::vector<VkSurfaceFormatKHR> formats(n);
  vkGetPhysicalDeviceSurfaceFormatsKHR(pd, m_surface, &n, formats.data());

  // BGRA matches our N32 color type, RGBA is the fallback
  VkSurfaceFormatKHR format = {};
  for (const auto& f : formats) {
    if (f.format == VK_FORMAT_B8G8R8A8_UNORM) {
      format = f;
      break;
    }
    if (f.format == VK_FORMAT_R8G8B8A8_UNORM && format.format == VK_FORMAT_UNDEFINED)
      format = f;
  }
  if (format.format == VK_FORMAT_UNDEFINED)
    return false;

  // On Wayland the client chooses the size (currentExtent is 0xFFFFFFFF)
  VkExtent2D extent = caps.currentExtent;
  if (extent.width == 0xFFFFFFFF) {
    extent.width =
      std::clamp<uint32_t>(uint32_t(size.w), caps.minImageExtent.width, caps.maxImageExtent.width);
    extent.height = std::clamp<uint32_t>(uint32_t(size.h),
                                         caps.minImageExtent.height,
                                         caps.maxImageExtent.height);
  }

  uint32_t imageCount = caps.minImageCount + 1;
  if (caps.maxImageCount > 0)
    imageCount = std::min(imageCount, caps.maxImageCount);

  VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  if (transparent && (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR))
    alpha = VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
  else if (!(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR))
    alpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;

  const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

  // FIFO blocks inside vkAcquireNextImageKHR/vkQueuePresentKHR until
  // the compositor shows the previous frame, which can be forever on
  // Wayland (e.g. the window is hidden or minimized). We redraw only
  // when something changes, so MAILBOX (or IMMEDIATE) is better.
  vkGetPhysicalDeviceSurfacePresentModesKHR(pd, m_surface, &n, nullptr);
  std::vector<VkPresentModeKHR> modes(n);
  vkGetPhysicalDeviceSurfacePresentModesKHR(pd, m_surface, &n, modes.data());
  VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
  for (const VkPresentModeKHR m : { VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR }) {
    if (std::find(modes.begin(), modes.end(), m) != modes.end()) {
      presentMode = m;
      break;
    }
  }

  VkSwapchainCreateInfoKHR sci = {};
  sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  sci.surface = m_surface;
  sci.minImageCount = imageCount;
  sci.imageFormat = format.format;
  sci.imageColorSpace = format.colorSpace;
  sci.imageExtent = extent;
  sci.imageArrayLayers = 1;
  sci.imageUsage = usage & caps.supportedUsageFlags;
  sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  sci.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
  sci.compositeAlpha = alpha;
  sci.presentMode = presentMode;
  sci.clipped = VK_TRUE;
  sci.oldSwapchain = oldSwapchain;
  if (vkCreateSwapchainKHR(dev, &sci, nullptr, &m_swapchain) != VK_SUCCESS) {
    m_swapchain = VK_NULL_HANDLE;
    return false;
  }

  vkGetSwapchainImagesKHR(dev, m_swapchain, &n, nullptr);
  m_images.resize(n);
  vkGetSwapchainImagesKHR(dev, m_swapchain, &n, m_images.data());

  const SkColorType colorType =
    (format.format == VK_FORMAT_B8G8R8A8_UNORM ? kBGRA_8888_SkColorType : kRGBA_8888_SkColorType);
  for (VkImage image : m_images) {
    GrVkImageInfo info;
    info.fImage = image;
    info.fImageTiling = VK_IMAGE_TILING_OPTIMAL;
    info.fImageLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    info.fFormat = format.format;
    info.fImageUsageFlags = sci.imageUsage;
    info.fSampleCount = 1;
    info.fLevelCount = 1;
    info.fCurrentQueueFamily = m_device->queueFamily();
    info.fSharingMode = VK_SHARING_MODE_EXCLUSIVE;

    const GrBackendRenderTarget rt =
      GrBackendRenderTargets::MakeVk(int(extent.width), int(extent.height), info);
    m_surfaces.push_back(SkSurfaces::WrapBackendRenderTarget(m_device->grCtx(),
                                                             rt,
                                                             kTopLeft_GrSurfaceOrigin,
                                                             colorType,
                                                             nullptr,
                                                             nullptr));
    if (!m_surfaces.back()) {
      destroySwapchain();
      return false;
    }
  }

  VkSemaphoreCreateInfo semInfo = {};
  semInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  for (size_t i = 0; i <= m_images.size(); ++i) {
    VkSemaphore s;
    vkCreateSemaphore(dev, &semInfo, nullptr, &s);
    m_acquireSemaphores.push_back(s);
  }
  for (size_t i = 0; i < m_images.size(); ++i) {
    VkSemaphore s;
    vkCreateSemaphore(dev, &semInfo, nullptr, &s);
    m_renderSemaphores.push_back(s);
  }

  m_format = format.format;
  m_size = size;
  m_transparent = transparent;
  return true;
}

bool VulkanSwapchain::present(SkSurface* src,
                              const int scale,
                              const gfx::Size& size,
                              const bool transparent)
{
  if (!m_surface || !src || size.w <= 0 || size.h <= 0)
    return false;

  if (!m_swapchain || size != m_size || transparent != m_transparent) {
    if (!createSwapchain(size, transparent)) {
      LOG(ERROR, "VK: Cannot create the swapchain (%dx%d)\n", size.w, size.h);
      return false;
    }
    LOG(INFO, "VK: Swapchain %dx%d, %d images\n", size.w, size.h, int(m_images.size()));
  }

  VkDevice dev = m_device->device();
  uint32_t index = 0;
  VkSemaphore acquire = VK_NULL_HANDLE;
  for (int tries = 0; tries < 2; ++tries) {
    acquire = m_acquireSemaphores[m_frame % m_acquireSemaphores.size()];
    const VkResult res =
      vkAcquireNextImageKHR(dev, m_swapchain, UINT64_MAX, acquire, VK_NULL_HANDLE, &index);
    if (res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR)
      break;
    if (res == VK_ERROR_OUT_OF_DATE_KHR && tries == 0 && createSwapchain(size, transparent))
      continue;
    LOG(ERROR, "VK: vkAcquireNextImageKHR failed (%d)\n", int(res));
    return false;
  }

  static const bool timing = (std::getenv("LAF_VK_TIMING") != nullptr);
  const auto t0 = std::chrono::steady_clock::now();
  auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };

  SkSurface* dst = m_surfaces[index].get();
  const GrBackendSemaphore waitSemaphore = GrBackendSemaphores::MakeVk(acquire);
  dst->wait(1, &waitSemaphore, false);

  // Draw the window surface scaled to the swapchain image
  SkCanvas* canvas = dst->getCanvas();
  SkPaint paint;
  paint.setBlendMode(SkBlendMode::kSrc);
  canvas->save();
  canvas->scale(SkScalar(scale), SkScalar(scale));
  src->draw(canvas, 0, 0, SkSamplingOptions(), &paint);
  canvas->restore();

  const GrBackendSemaphore signalSemaphore = GrBackendSemaphores::MakeVk(m_renderSemaphores[index]);
  GrFlushInfo flushInfo;
  flushInfo.fNumSemaphores = 1;
  flushInfo.fSignalSemaphores = const_cast<GrBackendSemaphore*>(&signalSemaphore);
  m_device->grCtx()->flush(dst, SkSurfaces::BackendSurfaceAccess::kPresent, flushInfo);
  const auto t1 = std::chrono::steady_clock::now();
  // Wait for the GPU so the semaphores can be reused safely.
  m_device->grCtx()->submit(GrSyncCpu::kYes);
  const auto t2 = std::chrono::steady_clock::now();

  VkPresentInfoKHR pi = {};
  pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  pi.waitSemaphoreCount = 1;
  pi.pWaitSemaphores = &m_renderSemaphores[index];
  pi.swapchainCount = 1;
  pi.pSwapchains = &m_swapchain;
  pi.pImageIndices = &index;
  const VkResult res = vkQueuePresentKHR(m_device->queue(), &pi);
  ++m_frame;
  if (timing) {
    const auto t3 = std::chrono::steady_clock::now();
    std::fprintf(stderr,
                 "VKT draw+flush %.2f submit-wait %.2f present %.2f ms\n",
                 ms(t0, t1),
                 ms(t1, t2),
                 ms(t2, t3));
  }

  if (res == VK_ERROR_OUT_OF_DATE_KHR)
    destroySwapchain(); // Re-created in the next present()
  return (res == VK_SUCCESS || res == VK_SUBOPTIMAL_KHR || res == VK_ERROR_OUT_OF_DATE_KHR);
}

} // namespace os
