// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_VULKAN_CACHE_INCLUDED
#define OS_WAYLAND_VULKAN_CACHE_INCLUDED
#pragma once

#include "include/gpu/GrContextOptions.h"

#include <map>
#include <mutex>
#include <string>

namespace os {

// Skia's persistent cache for a Vulkan device: compiled shaders
// (SPIR-V) and the driver's VkPipelineCache data, so the pipelines
// don't have to be compiled again on each start. Stored in one file
// per GPU and driver (named after the device's pipelineCacheUUID) in
// $XDG_CACHE_HOME/<app>/vulkan/.
class VulkanPipelineCache : public GrContextOptions::PersistentCache {
public:
  explicit VulkanPipelineCache(const std::string& filename);

  sk_sp<SkData> load(const SkData& key) override;
  void store(const SkData& key, const SkData& data, const SkString& description) override;

  // Writes the file if something changed.
  void save();

  const std::string& filename() const { return m_filename; }

  // Directory for the cache files ("" if there is no home directory).
  static std::string directory();

private:
  void read();

  std::string m_filename;
  std::mutex m_mutex;
  std::map<std::string, std::string> m_entries;
  size_t m_totalSize = 0;
  bool m_dirty = false;
};

} // namespace os

#endif
