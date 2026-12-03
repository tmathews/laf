// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/tablet.h"

#include "os/wayland/wayland.h"
#include "os/wayland/window.h"

#include "cursor-shape-v1-client-protocol.h"
#include "tablet-v2-client-protocol.h"
#include "viewporter-client-protocol.h"

#include <linux/input-event-codes.h>
#include <wayland-client.h>

#include <algorithm>

namespace os {

namespace {

// The listeners are filled field by field (instead of with aggregate
// initialization) because the generated structs have more fields in
// newer versions of the protocol. We bind version 1, so only the
// version 1 events are sent.

zwp_tablet_seat_v2_listener make_seat_listener()
{
  zwp_tablet_seat_v2_listener l = {};
  l.tablet_added = [](void* data, zwp_tablet_seat_v2*, zwp_tablet_v2* tablet) {
    static_cast<TabletWayland*>(data)->onTabletAdded(tablet);
  };
  l.tool_added = [](void* data, zwp_tablet_seat_v2*, zwp_tablet_tool_v2* tool) {
    static_cast<TabletWayland*>(data)->onToolAdded(tool);
  };
  l.pad_added = [](void* data, zwp_tablet_seat_v2*, zwp_tablet_pad_v2* pad) {
    static_cast<TabletWayland*>(data)->onPadAdded(pad);
  };
  return l;
}

zwp_tablet_v2_listener make_tablet_listener()
{
  zwp_tablet_v2_listener l = {};
  l.name = [](void*, zwp_tablet_v2*, const char*) {};
  l.id = [](void*, zwp_tablet_v2*, uint32_t, uint32_t) {};
  l.path = [](void*, zwp_tablet_v2*, const char*) {};
  l.done = [](void*, zwp_tablet_v2*) {};
  l.removed = [](void* data, zwp_tablet_v2* tablet) {
    static_cast<TabletWayland*>(data)->onTabletRemoved(tablet);
  };
  return l;
}

zwp_tablet_tool_v2_listener make_tool_listener()
{
  zwp_tablet_tool_v2_listener l = {};
  l.type = [](void* data, zwp_tablet_tool_v2* tool, uint32_t type) {
    static_cast<TabletWayland*>(data)->onToolType(tool, type);
  };
  l.hardware_serial = [](void*, zwp_tablet_tool_v2*, uint32_t, uint32_t) {};
  l.hardware_id_wacom = [](void*, zwp_tablet_tool_v2*, uint32_t, uint32_t) {};
  l.capability = [](void*, zwp_tablet_tool_v2*, uint32_t) {};
  l.done = [](void*, zwp_tablet_tool_v2*) {};
  l.removed = [](void* data, zwp_tablet_tool_v2* tool) {
    static_cast<TabletWayland*>(data)->onToolRemoved(tool);
  };
  l.proximity_in =
    [](void* data, zwp_tablet_tool_v2* tool, uint32_t serial, zwp_tablet_v2*, wl_surface* surface) {
      static_cast<TabletWayland*>(data)->onProximityIn(tool, serial, surface);
    };
  l.proximity_out = [](void* data, zwp_tablet_tool_v2* tool) {
    static_cast<TabletWayland*>(data)->onProximityOut(tool);
  };
  l.down = [](void* data, zwp_tablet_tool_v2* tool, uint32_t serial) {
    static_cast<TabletWayland*>(data)->onDown(tool, serial);
  };
  l.up = [](void* data, zwp_tablet_tool_v2* tool) {
    static_cast<TabletWayland*>(data)->onUp(tool);
  };
  l.motion = [](void* data, zwp_tablet_tool_v2* tool, wl_fixed_t x, wl_fixed_t y) {
    static_cast<TabletWayland*>(data)->onMotion(tool, x, y);
  };
  l.pressure = [](void* data, zwp_tablet_tool_v2* tool, uint32_t pressure) {
    static_cast<TabletWayland*>(data)->onPressure(tool, pressure);
  };
  l.distance = [](void*, zwp_tablet_tool_v2*, uint32_t) {};
  l.tilt = [](void*, zwp_tablet_tool_v2*, wl_fixed_t, wl_fixed_t) {};
  l.rotation = [](void*, zwp_tablet_tool_v2*, wl_fixed_t) {};
  l.slider = [](void*, zwp_tablet_tool_v2*, int32_t) {};
  l.wheel = [](void*, zwp_tablet_tool_v2*, wl_fixed_t, int32_t) {};
  l.button =
    [](void* data, zwp_tablet_tool_v2* tool, uint32_t serial, uint32_t button, uint32_t state) {
      static_cast<TabletWayland*>(data)->onButton(tool, serial, button, state);
    };
  l.frame = [](void* data, zwp_tablet_tool_v2* tool, uint32_t) {
    static_cast<TabletWayland*>(data)->onFrame(tool);
  };
  return l;
}

const zwp_tablet_seat_v2_listener g_seatListener = make_seat_listener();
const zwp_tablet_v2_listener g_tabletListener = make_tablet_listener();
const zwp_tablet_tool_v2_listener g_toolListener = make_tool_listener();

PointerType get_pointer_type(const uint32_t type)
{
  switch (type) {
    case ZWP_TABLET_TOOL_V2_TYPE_ERASER: return PointerType::Eraser;
    case ZWP_TABLET_TOOL_V2_TYPE_MOUSE:
    case ZWP_TABLET_TOOL_V2_TYPE_LENS:   return PointerType::Cursor;
    case ZWP_TABLET_TOOL_V2_TYPE_FINGER: return PointerType::Touch;
    // Pen, brush, pencil, airbrush
    default:                             return PointerType::Pen;
  }
}

// Same mapping as GTK: the first stylus button is the middle button
// and the second one the right button.
Event::MouseButton get_tool_button(const uint32_t button)
{
  switch (button) {
    case BTN_STYLUS:  return Event::MiddleButton;
    case BTN_STYLUS2: return Event::RightButton;
#ifdef BTN_STYLUS3
    case BTN_STYLUS3: return Event::X1Button;
#endif
    // Tablet mice and lens cursors
    case BTN_LEFT:   return Event::LeftButton;
    case BTN_RIGHT:  return Event::RightButton;
    case BTN_MIDDLE: return Event::MiddleButton;
    case BTN_SIDE:   return Event::X1Button;
    case BTN_EXTRA:  return Event::X2Button;
  }
  return Event::NoneButton;
}

} // anonymous namespace

TabletWayland::TabletWayland(Wayland* wl, zwp_tablet_manager_v2* manager, wl_seat* seat)
  : m_wl(wl)
  , m_manager(manager)
{
  m_seat = zwp_tablet_manager_v2_get_tablet_seat(manager, seat);
  zwp_tablet_seat_v2_add_listener(m_seat, &g_seatListener, this);
}

TabletWayland::~TabletWayland()
{
  for (auto& kv : m_tools)
    destroyTool(kv.first, kv.second);
  m_tools.clear();
  for (zwp_tablet_v2* tablet : m_tablets)
    zwp_tablet_v2_destroy(tablet);
  m_tablets.clear();
  if (m_seat)
    zwp_tablet_seat_v2_destroy(m_seat);
}

TabletWayland::Tool* TabletWayland::findTool(zwp_tablet_tool_v2* tool)
{
  auto it = m_tools.find(tool);
  return (it != m_tools.end() ? &it->second : nullptr);
}

void TabletWayland::destroyTool(zwp_tablet_tool_v2* tool, Tool& t)
{
  if (t.shapeDevice)
    wp_cursor_shape_device_v1_destroy(t.shapeDevice);
  if (t.cursorViewport)
    wp_viewport_destroy(t.cursorViewport);
  if (t.cursorSurface)
    wl_surface_destroy(t.cursorSurface);
  zwp_tablet_tool_v2_destroy(tool);
}

void TabletWayland::onTabletAdded(zwp_tablet_v2* tablet)
{
  zwp_tablet_v2_add_listener(tablet, &g_tabletListener, this);
  m_tablets.push_back(tablet);
}

void TabletWayland::onTabletRemoved(zwp_tablet_v2* tablet)
{
  auto it = std::find(m_tablets.begin(), m_tablets.end(), tablet);
  if (it != m_tablets.end())
    m_tablets.erase(it);
  zwp_tablet_v2_destroy(tablet);
}

void TabletWayland::onToolAdded(zwp_tablet_tool_v2* tool)
{
  Tool& t = m_tools[tool];
  zwp_tablet_tool_v2_add_listener(tool, &g_toolListener, this);

  if (m_wl->cursorShapeManager()) {
    t.shapeDevice = wp_cursor_shape_manager_v1_get_tablet_tool_v2(m_wl->cursorShapeManager(), tool);
  }
  // Each tool needs its own surface for cursor images.
  t.cursorSurface = wl_compositor_create_surface(m_wl->compositor());
  if (m_wl->viewporter())
    t.cursorViewport = wp_viewporter_get_viewport(m_wl->viewporter(), t.cursorSurface);
}

void TabletWayland::onPadAdded(zwp_tablet_pad_v2* pad)
{
  // TODO Support pad buttons/rings/strips (e.g. as shortcuts)
  zwp_tablet_pad_v2_destroy(pad);
}

void TabletWayland::onToolType(zwp_tablet_tool_v2* tool, const uint32_t type)
{
  if (Tool* t = findTool(tool))
    t->pointerType = get_pointer_type(type);
}

void TabletWayland::onToolRemoved(zwp_tablet_tool_v2* tool)
{
  auto it = m_tools.find(tool);
  if (it == m_tools.end())
    return;
  destroyTool(tool, it->second);
  m_tools.erase(it);
}

void TabletWayland::forgetWindow(WindowWayland* window)
{
  for (auto& kv : m_tools) {
    if (kv.second.window == window) {
      kv.second.window = nullptr;
      kv.second.isDown = false;
    }
  }
}

void TabletWayland::updateCursor(WindowWayland* window)
{
  for (auto& kv : m_tools) {
    Tool& t = kv.second;
    if (t.window != window)
      continue;

    Wayland::CursorTarget target;
    target.tool = kv.first;
    target.shapeDevice = t.shapeDevice;
    target.surface = t.cursorSurface;
    target.viewport = t.cursorViewport;
    target.serial = t.proximitySerial;
    m_wl->applyCursor(window, target);
  }
}

void TabletWayland::onProximityIn(zwp_tablet_tool_v2* tool,
                                  const uint32_t serial,
                                  wl_surface* surface)
{
  Tool* t = findTool(tool);
  if (!t)
    return;
  t->window = m_wl->windowFromSurface(surface);
  t->proximitySerial = serial;
  t->enter = (t->window != nullptr);
  t->pressure = 0.0f;
}

void TabletWayland::onProximityOut(zwp_tablet_tool_v2* tool)
{
  if (Tool* t = findTool(tool))
    t->leave = true;
}

void TabletWayland::onDown(zwp_tablet_tool_v2* tool, const uint32_t serial)
{
  if (Tool* t = findTool(tool)) {
    t->down = true;
    t->up = false;
  }
  m_wl->setLastInputSerial(serial);
}

void TabletWayland::onUp(zwp_tablet_tool_v2* tool)
{
  if (Tool* t = findTool(tool))
    t->up = true;
}

void TabletWayland::onMotion(zwp_tablet_tool_v2* tool, const int32_t x, const int32_t y)
{
  if (Tool* t = findTool(tool)) {
    t->x = x;
    t->y = y;
    t->moved = true;
  }
}

void TabletWayland::onPressure(zwp_tablet_tool_v2* tool, const uint32_t pressure)
{
  if (Tool* t = findTool(tool))
    t->pressure = float(pressure) / 65535.0f;
}

void TabletWayland::onButton(zwp_tablet_tool_v2* tool,
                             const uint32_t serial,
                             const uint32_t button,
                             const uint32_t state)
{
  Tool* t = findTool(tool);
  if (!t)
    return;
  const Event::MouseButton mb = get_tool_button(button);
  const bool pressed = (state == ZWP_TABLET_TOOL_V2_BUTTON_STATE_PRESSED);
  if (mb != Event::NoneButton)
    t->buttons.push_back({ mb, pressed });
  if (pressed)
    m_wl->setLastInputSerial(serial);
}

void TabletWayland::queueEvent(Tool& t, const Event::Type type, const Event::MouseButton button)
{
  Event ev;
  ev.setType(type);
  ev.setButton(button);
  ev.setModifiers(m_wl->keyModifiers());
  ev.setPosition(t.window->surfaceToLaf(t.x, t.y));
  ev.setPointerType(t.pointerType);
  ev.setPressure(t.pressure);
  t.window->queueMouseEvent(ev);
}

void TabletWayland::onFrame(zwp_tablet_tool_v2* tool)
{
  Tool* tp = findTool(tool);
  if (!tp)
    return;
  Tool& t = *tp;

  if (t.window) {
    if (t.enter) {
      queueEvent(t, Event::MouseEnter, Event::NoneButton);
      m_wl->applyCursor(t.window,
                        { nullptr, tool, t.shapeDevice, t.cursorSurface, t.cursorViewport, t.proximitySerial });
    }

    if (t.moved || t.enter)
      m_wl->setLastPointerPosition(t.window, t.x, t.y);

    // The pen tip is the left button
    if (t.down && !t.isDown) {
      if (t.moved)
        queueEvent(t, Event::MouseMove, Event::NoneButton);
      queueEvent(t, Event::MouseDown, Event::LeftButton);
      t.isDown = true;
    }
    else if (t.moved) {
      queueEvent(t, Event::MouseMove, Event::NoneButton);
    }

    for (const auto& b : t.buttons)
      queueEvent(t, b.pressed ? Event::MouseDown : Event::MouseUp, b.button);

    if (t.up && t.isDown) {
      t.pressure = 0.0f;
      queueEvent(t, Event::MouseUp, Event::LeftButton);
      t.isDown = false;
    }

    if (t.leave) {
      // Release the tip if the tool leaves without an "up" event
      if (t.isDown) {
        queueEvent(t, Event::MouseUp, Event::LeftButton);
        t.isDown = false;
      }
      queueEvent(t, Event::MouseLeave, Event::NoneButton);
      t.window = nullptr;
    }
  }

  t.enter = t.leave = t.moved = t.down = t.up = false;
  t.buttons.clear();
}

} // namespace os
