// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/data_device.h"

#include "base/hex.h"
#include "base/log.h"
#include "base/split_string.h"
#include "base/trim_string.h"
#include "os/dnd.h"
#include "os/event.h"
#include "os/wayland/wayland.h"
#include "os/wayland/window.h"

#include <wayland-client.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace os {

namespace {

const char* const kUriListMimeType = "text/uri-list";
// Images dragged from web browsers (e.g. Firefox) or image viewers,
// in order of preference.
struct ImageMimeType {
  const char* mime;
  SurfaceRef (*decode)(const uint8_t* buf, uint32_t len);
};
const ImageMimeType kImageMimeTypes[] = {
  { "image/png",  decode_png },
  { "image/jpeg", decode_jpg },
  { "image/gif",  decode_gif },
  { "image/bmp",  decode_bmp },
};

// Max time without receiving data from the other client
constexpr int kReadTimeoutMsecs = 2000;

const wl_data_offer_listener g_offerListener = {
  // offer
  [](void* data, wl_data_offer* offer, const char* mime) {
    static_cast<DataDeviceWayland*>(data)->onOfferMimeType(offer, mime);
  },
  // source_actions (v3)
  [](void* data, wl_data_offer* offer, uint32_t actions) {
    static_cast<DataDeviceWayland*>(data)->onOfferSourceActions(offer, actions);
  },
  // action (v3)
  [](void*, wl_data_offer*, uint32_t) {},
};

const wl_data_device_listener g_deviceListener = {
  // data_offer
  [](void* data, wl_data_device*, wl_data_offer* offer) {
    static_cast<DataDeviceWayland*>(data)->onDataOffer(offer);
  },
  // enter
  [](void* data,
     wl_data_device*,
     uint32_t serial,
     wl_surface* surface,
     wl_fixed_t x,
     wl_fixed_t y,
     wl_data_offer* offer) {
    static_cast<DataDeviceWayland*>(data)->onEnter(serial, surface, x, y, offer);
  },
  // leave
  [](void* data, wl_data_device*) { static_cast<DataDeviceWayland*>(data)->onLeave(); },
  // motion
  [](void* data, wl_data_device*, uint32_t, wl_fixed_t x, wl_fixed_t y) {
    static_cast<DataDeviceWayland*>(data)->onMotion(x, y);
  },
  // drop
  [](void* data, wl_data_device*) { static_cast<DataDeviceWayland*>(data)->onDrop(); },
  // selection
  [](void* data, wl_data_device*, wl_data_offer* offer) {
    static_cast<DataDeviceWayland*>(data)->onSelection(offer);
  },
};

const wl_data_source_listener g_sourceListener = {
  // target
  [](void*, wl_data_source*, const char*) {},
  // send
  [](void* data, wl_data_source* source, const char* mime, int32_t fd) {
    static_cast<DataDeviceWayland*>(data)->onSourceSend(source, mime, fd);
  },
  // cancelled
  [](void* data, wl_data_source* source) {
    static_cast<DataDeviceWayland*>(data)->onSourceCancelled(source);
  },
  // dnd_drop_performed (v3)
  [](void*, wl_data_source*) {},
  // dnd_finished (v3)
  [](void*, wl_data_source*) {},
  // action (v3)
  [](void*, wl_data_source*, uint32_t) {},
};

bool write_all(const int fd, const char* buf, size_t len)
{
  while (len > 0) {
    const ssize_t n = write(fd, buf, len);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      if (errno == EAGAIN) {
        pollfd pfd = { fd, POLLOUT, 0 };
        if (poll(&pfd, 1, kReadTimeoutMsecs) <= 0)
          return false;
        continue;
      }
      return false;
    }
    buf += n;
    len -= size_t(n);
  }
  return true;
}

bool read_all(const int fd, std::vector<char>& output)
{
  output.clear();
  char buf[64 * 1024];
  while (true) {
    pollfd pfd = { fd, POLLIN, 0 };
    const int ret = poll(&pfd, 1, kReadTimeoutMsecs);
    if (ret < 0) {
      if (errno == EINTR)
        continue;
      return false;
    }
    if (ret == 0) {
      LOG(ERROR, "WL: Timeout reading data from other client\n");
      return false;
    }
    const ssize_t n = ::read(fd, buf, sizeof(buf));
    if (n < 0) {
      if (errno == EINTR || errno == EAGAIN)
        continue;
      return false;
    }
    if (n == 0)
      return true; // EOF
    output.insert(output.end(), buf, buf + n);
  }
}

std::string decode_file_url(const std::string& in)
{
  std::string out;
  out.reserve(in.size());

  size_t i = 0;
  if (std::strncmp(in.c_str(), "file://", 7) == 0)
    i = 7;
  else if (in.find("://") != std::string::npos)
    return std::string(); // Not a local file

  for (; i < in.size(); ++i) {
    char c = in[i];
    if (c == '%' && i + 2 < in.size()) {
      c = char((base::hex_to_int(in[i + 1]) << 4) | base::hex_to_int(in[i + 2]));
      i += 2;
    }
    out.push_back(c);
  }

  base::trim_string(out, out);
  return out;
}

base::paths parse_uri_list(const std::vector<char>& data)
{
  base::paths files;
  std::vector<std::string> lines;
  base::split_string(std::string(data.begin(), data.end()), lines, "\n");
  for (auto& line : lines) {
    base::trim_string(line, line); // Remove \r
    if (line.empty() || line[0] == '#')
      continue;
    std::string file = decode_file_url(line);
    if (!file.empty())
      files.push_back(file);
  }
  return files;
}

class DragDataProviderWayland : public DragDataProvider {
public:
  DragDataProviderWayland(const base::paths& paths, const SurfaceRef& image)
    : m_paths(paths)
    , m_image(image)
  {
  }
  base::paths getPaths() override { return m_paths; }
#if CLIP_ENABLE_IMAGE
  SurfaceRef getImage() override { return m_image; }
#endif
  std::string getUrl() override { return {}; }
  bool contains(DragDataItemType type) override
  {
    switch (type) {
      case DragDataItemType::Paths: return !m_paths.empty();
#if CLIP_ENABLE_IMAGE
      case DragDataItemType::Image: return m_image != nullptr;
#endif
      default:                      return false;
    }
  }

private:
  base::paths m_paths;
  SurfaceRef m_image;
};

uint32_t to_wl_action(const DropOperation op)
{
  switch (op) {
    case DropOperation::Copy: return WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY;
    case DropOperation::Move: return WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE;
    case DropOperation::Link: return WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK;
    default:                  return WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE;
  }
}

} // anonymous namespace

bool DataDeviceWayland::Offer::hasMimeType(const std::string& mime) const
{
  return std::find(mimeTypes.begin(), mimeTypes.end(), mime) != mimeTypes.end();
}

DataDeviceWayland::DataDeviceWayland(Wayland* wl, wl_data_device_manager* manager, wl_seat* seat)
  : m_wl(wl)
  , m_managerVersion(wl_proxy_get_version(reinterpret_cast<wl_proxy*>(manager)))
{
  m_device = wl_data_device_manager_get_data_device(manager, seat);
  wl_data_device_add_listener(m_device, &g_deviceListener, this);
}

DataDeviceWayland::~DataDeviceWayland()
{
  if (m_source)
    wl_data_source_destroy(m_source);
  for (auto& kv : m_offers)
    wl_data_offer_destroy(kv.first);
  m_offers.clear();
  if (m_device) {
    if (m_managerVersion >= WL_DATA_DEVICE_RELEASE_SINCE_VERSION)
      wl_data_device_release(m_device);
    else
      wl_data_device_destroy(m_device);
  }
}

void DataDeviceWayland::destroyOffer(wl_data_offer* offer)
{
  if (!offer)
    return;
  auto it = m_offers.find(offer);
  if (it != m_offers.end())
    m_offers.erase(it);
  wl_data_offer_destroy(offer);
}

// ---------------------------------------------------------------------
// Offers

void DataDeviceWayland::onDataOffer(wl_data_offer* offer)
{
  m_offers[offer] = Offer();
  wl_data_offer_add_listener(offer, &g_offerListener, this);
}

void DataDeviceWayland::onOfferMimeType(wl_data_offer* offer, const char* mime)
{
  auto it = m_offers.find(offer);
  if (it != m_offers.end() && mime)
    it->second.mimeTypes.push_back(mime);
}

void DataDeviceWayland::onOfferSourceActions(wl_data_offer* offer, const uint32_t actions)
{
  auto it = m_offers.find(offer);
  if (it != m_offers.end())
    it->second.sourceActions = actions;
}

bool DataDeviceWayland::receive(wl_data_offer* offer,
                                const std::string& mime,
                                std::vector<char>& output)
{
  int fds[2];
  if (pipe2(fds, O_CLOEXEC) != 0)
    return false;

  wl_data_offer_receive(offer, mime.c_str(), fds[1]);
  close(fds[1]);
  wl_display_flush(m_wl->display());

  const bool ok = read_all(fds[0], output);
  close(fds[0]);
  return ok;
}

// ---------------------------------------------------------------------
// Clipboard

void DataDeviceWayland::onSelection(wl_data_offer* offer)
{
  // The previous selection offer is not valid anymore.
  if (m_selection && m_selection != offer)
    destroyOffer(m_selection);
  m_selection = offer;
}

bool DataDeviceWayland::set_selection(const std::vector<std::string>& mimeTypes, Provider provider)
{
  wl_data_source* oldSource = m_source;
  m_source = nullptr;
  m_sourceMimeTypes.clear();
  m_provider = nullptr;

  const uint32_t serial = m_wl->lastInputSerial();

  if (mimeTypes.empty()) {
    wl_data_device_set_selection(m_device, nullptr, serial);
  }
  else {
    m_source = wl_data_device_manager_create_data_source(m_wl->dataDeviceManager());
    wl_data_source_add_listener(m_source, &g_sourceListener, this);
    for (const auto& mime : mimeTypes)
      wl_data_source_offer(m_source, mime.c_str());
    m_sourceMimeTypes = mimeTypes;
    m_provider = std::move(provider);
    wl_data_device_set_selection(m_device, m_source, serial);
  }

  if (oldSource)
    wl_data_source_destroy(oldSource);

  wl_display_flush(m_wl->display());
  return true;
}

std::vector<std::string> DataDeviceWayland::mime_types()
{
  if (m_source)
    return m_sourceMimeTypes;

  if (m_selection) {
    auto it = m_offers.find(m_selection);
    if (it != m_offers.end())
      return it->second.mimeTypes;
  }
  return {};
}

bool DataDeviceWayland::read(const std::string& mime, std::vector<char>& output)
{
  // Reading our own selection through the compositor would deadlock
  // (we have to answer the send request while we are reading).
  if (m_source) {
    if (!m_provider)
      return false;
    return m_provider(mime, output);
  }

  if (!m_selection)
    return false;
  return receive(m_selection, mime, output);
}

void DataDeviceWayland::onSourceSend(wl_data_source* source, const char* mime, const int fd)
{
  std::vector<char> data;
  if (source == m_source && m_provider && mime && m_provider(mime, data)) {
    // The other end could be slow to read, write in blocking mode.
    const int flags = fcntl(fd, F_GETFL);
    if (flags >= 0)
      fcntl(fd, F_SETFL, flags & ~O_NONBLOCK);
    if (!write_all(fd, data.data(), data.size()))
      LOG(ERROR, "WL: Error writing clipboard data (%s)\n", mime);
  }
  close(fd);
}

void DataDeviceWayland::onSourceCancelled(wl_data_source* source)
{
  // Other client owns the clipboard now.
  if (source == m_source) {
    m_source = nullptr;
    m_sourceMimeTypes.clear();
    m_provider = nullptr;
  }
  wl_data_source_destroy(source);
}

// ---------------------------------------------------------------------
// Drag & drop

DropOperation DataDeviceWayland::supportedOperations() const
{
  auto it = m_offers.find(m_dndOffer);
  if (it == m_offers.end())
    return DropOperation::None;

  // Before wl_data_device_manager v3 there are no actions, it's always
  // a copy.
  if (m_managerVersion < 3)
    return DropOperation::Copy;

  int ops = 0;
  const uint32_t actions = it->second.sourceActions;
  if (actions & WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY)
    ops |= int(DropOperation::Copy);
  if (actions & WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE)
    ops |= int(DropOperation::Move);
  if (actions & WL_DATA_DEVICE_MANAGER_DND_ACTION_ASK)
    ops |= int(DropOperation::Link);
  return DropOperation(ops);
}

void DataDeviceWayland::onEnter(const uint32_t serial,
                                wl_surface* surface,
                                const int32_t x,
                                const int32_t y,
                                wl_data_offer* offer)
{
  // An offer from our own drag (we don't start drags yet) or an
  // unknown surface.
  m_dndWindow = m_wl->windowFromSurface(surface);
  m_dndOffer = offer;
  m_dndSerial = serial;
  m_dndResult = DropOperation::None;
  if (!m_dndWindow || !offer) {
    if (offer)
      wl_data_offer_accept(offer, serial, nullptr);
    return;
  }

  m_dndPosition = m_dndWindow->surfaceToLaf(x, y);

  DragEvent ev(m_dndWindow, supportedOperations(), m_dndPosition, nullptr);
  m_dndWindow->notifyDragEnter(ev);

  onMotion(x, y);
}

void DataDeviceWayland::onMotion(const int32_t x, const int32_t y)
{
  if (!m_dndWindow || !m_dndOffer)
    return;

  m_dndPosition = m_dndWindow->surfaceToLaf(x, y);

  DragEvent ev(m_dndWindow, supportedOperations(), m_dndPosition, nullptr);
  m_dndWindow->notifyDrag(ev);

  m_dndResult = ev.dropResult();
  if (!m_dndWindow->hasDragTarget())
    m_dndResult = DropOperation::Copy; // For the DropFiles event

  updateDragStatus();
}

void DataDeviceWayland::updateDragStatus()
{
  auto it = m_offers.find(m_dndOffer);
  const char* mime = nullptr;
  if (it != m_offers.end()) {
    if (it->second.hasMimeType(kUriListMimeType))
      mime = kUriListMimeType;
#if CLIP_ENABLE_IMAGE
    else {
      for (const auto& image : kImageMimeTypes) {
        if (it->second.hasMimeType(image.mime)) {
          mime = image.mime;
          break;
        }
      }
    }
#endif
  }
  const bool accept = (mime && m_dndResult != DropOperation::None);

  wl_data_offer_accept(m_dndOffer, m_dndSerial, accept ? mime : nullptr);

  if (m_managerVersion >= 3) {
    const uint32_t action = (accept ? to_wl_action(m_dndResult) :
                                      WL_DATA_DEVICE_MANAGER_DND_ACTION_NONE);
    wl_data_offer_set_actions(m_dndOffer, action, action);
  }
}

void DataDeviceWayland::onLeave()
{
  if (m_dndWindow) {
    DragEvent ev(m_dndWindow, supportedOperations(), m_dndPosition, nullptr);
    m_dndWindow->notifyDragLeave(ev);
  }
  if (m_dndOffer)
    destroyOffer(m_dndOffer);
  m_dndOffer = nullptr;
  m_dndWindow = nullptr;
}

void DataDeviceWayland::onDrop()
{
  WindowWayland* window = m_dndWindow;
  wl_data_offer* offer = m_dndOffer;
  if (!window || !offer)
    return;

  auto it = m_offers.find(offer);
  if (it != m_offers.end()) {
    std::string types;
    for (const auto& mime : it->second.mimeTypes)
      types += (types.empty() ? "" : ", ") + mime;
    LOG(VERBOSE, "WL: Drop offered as: %s\n", types.c_str());
  }

  base::paths files;
  if (it != m_offers.end() && it->second.hasMimeType(kUriListMimeType)) {
    std::vector<char> data;
    if (receive(offer, kUriListMimeType, data))
      files = parse_uri_list(data);
  }

  // Without local files (e.g. an image dragged from a web browser
  // offers its http URL in text/uri-list), use the image itself.
  SurfaceRef image;
#if CLIP_ENABLE_IMAGE
  if (files.empty() && it != m_offers.end()) {
    for (const auto& type : kImageMimeTypes) {
      std::vector<char> data;
      if (it->second.hasMimeType(type.mime) && receive(offer, type.mime, data) && !data.empty()) {
        image = type.decode(reinterpret_cast<const uint8_t*>(data.data()), uint32_t(data.size()));
        if (image)
          break;
      }
    }
  }
#endif

  bool accepted = false;
  if (!files.empty() || image) {
    DragEvent ev(window,
                 supportedOperations(),
                 m_dndPosition,
                 std::make_unique<DragDataProviderWayland>(files, image));
    window->notifyDrop(ev);
    accepted = ev.acceptDrop();

    // DropFiles event for backward compatibility (same as X11)
    if (!accepted && !files.empty() && !window->hasDragTarget()) {
      Event dropEv;
      dropEv.setType(Event::DropFiles);
      dropEv.setFiles(files);
      dropEv.setPosition(m_dndPosition);
      window->queueEvent(dropEv);
      accepted = true;
    }
  }

  if (accepted && m_managerVersion >= 3)
    wl_data_offer_finish(offer);

  // We are done with this offer (some compositors don't send a leave
  // event after the drop).
  destroyOffer(offer);
  m_dndOffer = nullptr;
  m_dndWindow = nullptr;
  wl_display_flush(m_wl->display());
}

} // namespace os
