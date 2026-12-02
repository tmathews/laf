// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_DATA_DEVICE_INCLUDED
#define OS_WAYLAND_DATA_DEVICE_INCLUDED
#pragma once

#include "gfx/point.h"
#include "os/dnd.h"

#if CLIP_EXTERNAL
  #include "clip_external.h"
#endif

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

struct wl_data_device;
struct wl_data_device_manager;
struct wl_data_offer;
struct wl_data_source;
struct wl_seat;
struct wl_surface;

namespace os {

class Wayland;
class WindowWayland;

// wl_data_device of our seat: the clipboard (as a transport for the
// clip library) and drag & drop of files into our windows.
class DataDeviceWayland
#if CLIP_EXTERNAL
  : public clip::external::transport
#endif
{
public:
  using Provider = std::function<bool(const std::string& mime, std::vector<char>& output)>;

  DataDeviceWayland(Wayland* wl, wl_data_device_manager* manager, wl_seat* seat);
  ~DataDeviceWayland();

  // Clipboard
  bool set_selection(const std::vector<std::string>& mime_types, Provider provider)
#if CLIP_EXTERNAL
    override
#endif
    ;
  std::vector<std::string> mime_types()
#if CLIP_EXTERNAL
    override
#endif
    ;
  bool read(const std::string& mime_type, std::vector<char>& output)
#if CLIP_EXTERNAL
    override
#endif
    ;

  // Listener callbacks
  void onDataOffer(wl_data_offer* offer);
  void onOfferMimeType(wl_data_offer* offer, const char* mime);
  void onOfferSourceActions(wl_data_offer* offer, uint32_t actions);
  void onSelection(wl_data_offer* offer);
  void onEnter(uint32_t serial, wl_surface* surface, int32_t x, int32_t y, wl_data_offer* offer);
  void onLeave();
  void onMotion(int32_t x, int32_t y);
  void onDrop();
  void onSourceSend(wl_data_source* source, const char* mime, int fd);
  void onSourceCancelled(wl_data_source* source);

private:
  struct Offer {
    std::vector<std::string> mimeTypes;
    uint32_t sourceActions = 0;
    bool hasMimeType(const std::string& mime) const;
  };

  void destroyOffer(wl_data_offer* offer);
  bool receive(wl_data_offer* offer, const std::string& mime, std::vector<char>& output);
  DropOperation supportedOperations() const;
  void updateDragStatus();

  Wayland* m_wl;
  uint32_t m_managerVersion;
  wl_data_device* m_device = nullptr;
  std::map<wl_data_offer*, Offer> m_offers;

  // Clipboard content offered by other clients
  wl_data_offer* m_selection = nullptr;

  // Our clipboard content
  wl_data_source* m_source = nullptr;
  std::vector<std::string> m_sourceMimeTypes;
  Provider m_provider;

  // Current drag & drop
  wl_data_offer* m_dndOffer = nullptr;
  WindowWayland* m_dndWindow = nullptr;
  uint32_t m_dndSerial = 0;
  gfx::Point m_dndPosition;
  DropOperation m_dndResult = DropOperation::None;
};

} // namespace os

#endif
