// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/shm_buffer.h"

#include "base/log.h"

#include <wayland-client.h>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

namespace os {

namespace {

int create_anonymous_file(size_t size)
{
  int fd = memfd_create("laf-shm", MFD_CLOEXEC | MFD_ALLOW_SEALING);
  if (fd < 0)
    return -1;

  int ret;
  do {
    ret = ftruncate(fd, off_t(size));
  } while (ret < 0 && errno == EINTR);

  if (ret < 0) {
    close(fd);
    return -1;
  }

  // The buffer size never changes after this point.
  fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_SEAL);
  return fd;
}

} // anonymous namespace

// static
void ShmBuffer::handleRelease(void* data, wl_buffer*)
{
  auto* self = static_cast<ShmBuffer*>(data);
  self->busy = false;
  if (self->onRelease)
    self->onRelease();
}

static const wl_buffer_listener g_bufferListener = { &ShmBuffer::handleRelease };

bool ShmBuffer::create(wl_shm* shm, const gfx::Size& size, const uint32_t format)
{
  destroy();

  if (size.w <= 0 || size.h <= 0)
    return false;

  const int stride = size.w * 4;
  const size_t bytes = size_t(stride) * size.h;

  const int fd = create_anonymous_file(bytes);
  if (fd < 0) {
    LOG(ERROR, "WL: Cannot create shared memory file (%s)\n", std::strerror(errno));
    return false;
  }

  void* data = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (data == MAP_FAILED) {
    LOG(ERROR, "WL: Cannot map shared memory (%s)\n", std::strerror(errno));
    close(fd);
    return false;
  }

  wl_shm_pool* pool = wl_shm_create_pool(shm, fd, int32_t(bytes));
  m_buffer = wl_shm_pool_create_buffer(pool, 0, size.w, size.h, stride, format);
  wl_shm_pool_destroy(pool);
  close(fd);

  wl_buffer_add_listener(m_buffer, &g_bufferListener, this);

  m_data = static_cast<uint8_t*>(data);
  m_bytes = bytes;
  m_stride = stride;
  m_size = size;
  m_format = format;
  busy = false;
  stale = gfx::Region(gfx::Rect(size));
  return true;
}

void ShmBuffer::destroy()
{
  if (m_buffer) {
    wl_buffer_destroy(m_buffer);
    m_buffer = nullptr;
  }
  if (m_data) {
    munmap(m_data, m_bytes);
    m_data = nullptr;
  }
  m_bytes = 0;
  m_stride = 0;
  m_size = gfx::Size();
  busy = false;
  stale.clear();
}

} // namespace os
