// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_TABLET_INCLUDED
#define OS_WAYLAND_TABLET_INCLUDED
#pragma once

#include "os/event.h"
#include "os/pointer_type.h"

#include <cstdint>
#include <map>
#include <vector>

struct wl_seat;
struct wl_surface;
struct wp_cursor_shape_device_v1;
struct wp_viewport;
struct zwp_tablet_manager_v2;
struct zwp_tablet_seat_v2;
struct zwp_tablet_tool_v2;
struct zwp_tablet_v2;
struct zwp_tablet_pad_v2;

namespace os {

class Wayland;
class WindowWayland;

// Pen tablets through the tablet-v2 protocol. Each tool (the tip of a
// pen, its eraser end, an airbrush, etc.) generates laf mouse events
// with PointerType::Pen/Eraser and pressure.
//
// When a client binds tablet-v2, compositors stop emulating a mouse
// for the tablet, so the stylus works in our windows even when the
// mouse pointer is somewhere else, and positions don't depend on how
// the compositor maps the tablet to the pointer.
class TabletWayland {
public:
  TabletWayland(Wayland* wl, zwp_tablet_manager_v2* manager, wl_seat* seat);
  ~TabletWayland();

  // Updates the cursor of the tools that are over the given window.
  void updateCursor(WindowWayland* window);
  void forgetWindow(WindowWayland* window);

  // Listener callbacks
  void onTabletAdded(zwp_tablet_v2* tablet);
  void onTabletRemoved(zwp_tablet_v2* tablet);
  void onToolAdded(zwp_tablet_tool_v2* tool);
  void onPadAdded(zwp_tablet_pad_v2* pad);
  void onToolType(zwp_tablet_tool_v2* tool, uint32_t type);
  void onToolRemoved(zwp_tablet_tool_v2* tool);
  void onProximityIn(zwp_tablet_tool_v2* tool, uint32_t serial, wl_surface* surface);
  void onProximityOut(zwp_tablet_tool_v2* tool);
  void onDown(zwp_tablet_tool_v2* tool, uint32_t serial);
  void onUp(zwp_tablet_tool_v2* tool);
  void onMotion(zwp_tablet_tool_v2* tool, int32_t x, int32_t y);
  void onPressure(zwp_tablet_tool_v2* tool, uint32_t pressure);
  void onButton(zwp_tablet_tool_v2* tool, uint32_t serial, uint32_t button, uint32_t state);
  void onFrame(zwp_tablet_tool_v2* tool);

private:
  struct Tool {
    PointerType pointerType = PointerType::Pen;
    wp_cursor_shape_device_v1* shapeDevice = nullptr;
    wl_surface* cursorSurface = nullptr;
    wp_viewport* cursorViewport = nullptr;
    // State
    WindowWayland* window = nullptr; // Window under the tool
    uint32_t proximitySerial = 0;
    int32_t x = 0; // wl_fixed_t
    int32_t y = 0;
    float pressure = 0.0f;
    bool isDown = false;
    // Changes in the current frame
    bool enter = false;
    bool leave = false;
    bool moved = false;
    bool down = false;
    bool up = false;
    struct Button {
      Event::MouseButton button;
      bool pressed;
    };
    std::vector<Button> buttons;
  };

  Tool* findTool(zwp_tablet_tool_v2* tool);
  void destroyTool(zwp_tablet_tool_v2* tool, Tool& t);
  void queueEvent(Tool& t, Event::Type type, Event::MouseButton button);

  Wayland* m_wl;
  zwp_tablet_manager_v2* m_manager;
  zwp_tablet_seat_v2* m_seat = nullptr;
  std::vector<zwp_tablet_v2*> m_tablets;
  std::map<zwp_tablet_tool_v2*, Tool> m_tools;
};

} // namespace os

#endif
