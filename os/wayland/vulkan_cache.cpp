// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/vulkan_cache.h"

#include "base/fs.h"
#include "base/log.h"
#include "os/system.h"

#include "include/core/SkData.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace os {

namespace {

const char kMagic[8] = { 'L', 'A', 'F', 'V', 'K', 'P', 'C', '1' };

// Don't let the file grow forever (e.g. many different pipelines over
// time); entries over the limit aren't stored.
const size_t kMaxTotalSize = 32 * 1024 * 1024;

bool read_u32(FILE* f, uint32_t& v)
{
  return std::fread(&v, sizeof(v), 1, f) == 1;
}

void write_u32(FILE* f, const uint32_t v)
{
  std::fwrite(&v, sizeof(v), 1, f);
}

} // anonymous namespace

VulkanPipelineCache::VulkanPipelineCache(const std::string& filename) : m_filename(filename)
{
  read();
}

// static
std::string VulkanPipelineCache::directory()
{
  std::string base;
  if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg && *xdg)
    base = xdg;
  else if (const char* home = std::getenv("HOME"); home && *home)
    base = base::join_path(home, ".cache");
  else
    return {};

  std::string app = (os::System::instance() ? os::System::instance()->appName() : std::string());
  std::transform(app.begin(), app.end(), app.begin(), [](unsigned char c) {
    return std::isalnum(c) ? char(std::tolower(c)) : '-';
  });
  if (app.empty())
    app = "laf";
  return base::join_path(base::join_path(base, app), "vulkan");
}

sk_sp<SkData> VulkanPipelineCache::load(const SkData& key)
{
  std::lock_guard lock(m_mutex);
  auto it = m_entries.find(std::string(static_cast<const char*>(key.data()), key.size()));
  if (it == m_entries.end())
    return nullptr;
  return SkData::MakeWithCopy(it->second.data(), it->second.size());
}

void VulkanPipelineCache::store(const SkData& key, const SkData& data, const SkString&)
{
  std::lock_guard lock(m_mutex);
  std::string k(static_cast<const char*>(key.data()), key.size());
  std::string v(static_cast<const char*>(data.data()), data.size());

  auto it = m_entries.find(k);
  const size_t oldSize = (it != m_entries.end() ? k.size() + it->second.size() : 0);
  if (it != m_entries.end() && it->second == v)
    return;
  if (m_totalSize - oldSize + k.size() + v.size() > kMaxTotalSize)
    return;

  m_totalSize = m_totalSize - oldSize + k.size() + v.size();
  m_entries[std::move(k)] = std::move(v);
  m_dirty = true;
}

void VulkanPipelineCache::read()
{
  FILE* f = std::fopen(m_filename.c_str(), "rb");
  if (!f)
    return;

  char magic[sizeof(kMagic)];
  uint32_t count = 0;
  bool ok = (std::fread(magic, sizeof(magic), 1, f) == 1 &&
             std::memcmp(magic, kMagic, sizeof(kMagic)) == 0 && read_u32(f, count));
  for (uint32_t i = 0; ok && i < count; ++i) {
    uint32_t keySize = 0, dataSize = 0;
    ok = read_u32(f, keySize) && read_u32(f, dataSize) &&
         m_totalSize + keySize + dataSize <= kMaxTotalSize;
    if (!ok)
      break;
    std::string k(keySize, '\0'), v(dataSize, '\0');
    ok = (std::fread(k.data(), 1, keySize, f) == keySize &&
          std::fread(v.data(), 1, dataSize, f) == dataSize);
    if (ok) {
      m_totalSize += keySize + dataSize;
      m_entries[std::move(k)] = std::move(v);
    }
  }
  std::fclose(f);

  if (!ok) {
    // A truncated or old file: start again
    LOG(INFO, "VK: Ignoring invalid pipeline cache %s\n", m_filename.c_str());
    m_entries.clear();
    m_totalSize = 0;
  }
  else {
    LOG(INFO, "VK: Pipeline cache with %d entries\n", int(m_entries.size()));
  }
}

void VulkanPipelineCache::save()
{
  std::lock_guard lock(m_mutex);
  if (!m_dirty)
    return;

  const std::string dir = base::get_file_path(m_filename);
  if (!base::is_directory(dir)) {
    try {
      base::make_all_directories(dir);
    }
    catch (const std::exception& e) {
      LOG(ERROR, "VK: Cannot create %s: %s\n", dir.c_str(), e.what());
      return;
    }
  }

  // Write a temporary file and rename it so a crash in the middle
  // doesn't leave a broken cache.
  const std::string tmp = m_filename + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (!f) {
    LOG(ERROR, "VK: Cannot write the pipeline cache %s\n", tmp.c_str());
    return;
  }
  std::fwrite(kMagic, sizeof(kMagic), 1, f);
  write_u32(f, uint32_t(m_entries.size()));
  for (const auto& [k, v] : m_entries) {
    write_u32(f, uint32_t(k.size()));
    write_u32(f, uint32_t(v.size()));
    std::fwrite(k.data(), 1, k.size(), f);
    std::fwrite(v.data(), 1, v.size(), f);
  }
  const bool ok = (std::fflush(f) == 0 && !std::ferror(f));
  std::fclose(f);
  if (!ok || std::rename(tmp.c_str(), m_filename.c_str()) != 0) {
    std::remove(tmp.c_str());
    LOG(ERROR, "VK: Cannot write the pipeline cache %s\n", m_filename.c_str());
    return;
  }
  m_dirty = false;
  LOG(INFO,
      "VK: Saved the pipeline cache (%d entries, %d KB)\n",
      int(m_entries.size()),
      int(m_totalSize / 1024));
}

} // namespace os
