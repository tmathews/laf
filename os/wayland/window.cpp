// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/window.h"

#include "base/debug.h"
#include "base/log.h"
#include "gfx/color_space.h"
#include "os/event_queue.h"
#include "os/system.h"
#include "os/wayland/screen.h"
#include "os/wayland/wayland.h"
#include "os/window_spec.h"

#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#include <wayland-client.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>

#define LAF_WL_DOUBLE_CLICK_TIMEOUT 250

namespace os {

namespace {

const wl_surface_listener g_surfaceListener = {
  // enter
  [](void* data, wl_surface*, wl_output* output) {
    static_cast<WindowWayland*>(data)->onSurfaceEnter(output);
  },
  // leave
  [](void* data, wl_surface*, wl_output* output) {
    static_cast<WindowWayland*>(data)->onSurfaceLeave(output);
  },
  // preferred_buffer_scale (v6)
  [](void* data, wl_surface*, int32_t factor) {
    static_cast<WindowWayland*>(data)->onPreferredBufferScale(factor);
  },
  // preferred_buffer_transform (v6)
  [](void*, wl_surface*, uint32_t) {},
};

const xdg_surface_listener g_xdgSurfaceListener = {
  [](void* data, xdg_surface*, uint32_t serial) {
    static_cast<WindowWayland*>(data)->onXdgSurfaceConfigure(serial);
  },
};

const xdg_toplevel_listener g_toplevelListener = {
  // configure
  [](void* data, xdg_toplevel*, int32_t width, int32_t height, wl_array* states) {
    std::vector<uint32_t> v;
    if (states) {
      const auto* begin = static_cast<const uint32_t*>(states->data);
      v.assign(begin, begin + states->size / sizeof(uint32_t));
    }
    static_cast<WindowWayland*>(data)->onToplevelConfigure(width, height, v);
  },
  // close
  [](void* data, xdg_toplevel*) { static_cast<WindowWayland*>(data)->onToplevelClose(); },
  // configure_bounds (v4)
  [](void*, xdg_toplevel*, int32_t, int32_t) {},
  // wm_capabilities (v5)
  [](void*, xdg_toplevel*, wl_array*) {},
};

const wp_fractional_scale_v1_listener g_fractionalScaleListener = {
  // preferred_scale
  [](void* data, wp_fractional_scale_v1*, uint32_t scale120) {
    static_cast<WindowWayland*>(data)->onFractionalScale(scale120);
  },
};

const wl_callback_listener g_frameListener = {
  [](void* data, wl_callback* callback, uint32_t) {
    static_cast<WindowWayland*>(data)->onFrameDone();
  },
};

std::string get_app_id()
{
  std::string id = System::instance()->appName();
  if (id.empty())
    id = "laf";
  std::transform(id.begin(), id.end(), id.begin(), [](unsigned char c) { return std::tolower(c); });
  return id;
}

} // anonymous namespace

bool WindowWayland::g_textInput = false;

WindowWayland::WindowWayland(const WindowSpec& spec)
  : m_scale(std::max(1, spec.scale()))
  , m_transparent(spec.transparent())
  , m_borderless(spec.borderless())
  , m_resizable(spec.resizable())
{
  Wayland* wl = Wayland::connect();
  if (!wl)
    throw WindowCreationException(
      "Cannot connect to a Wayland compositor (check that WAYLAND_DISPLAY is set)");

  // Initial size. There is no position on Wayland.
  gfx::Rect rc;
  if (!spec.contentRect().isEmpty())
    rc = spec.contentRect();
  else if (!spec.frame().isEmpty())
    rc = spec.frame();
  m_size = rc.size();
  if (m_size.w <= 0 || m_size.h <= 0)
    m_size = gfx::Size(640, 480);
  m_restoredSize = m_size;

  m_surface = wl_compositor_create_surface(wl->compositor());
  if (!m_surface)
    throw WindowCreationException("Cannot create a Wayland surface");
  wl_surface_add_listener(m_surface, &g_surfaceListener, this);

  // Use the scale of the first output until the compositor tells us
  // where the window is.
  if (!wl->outputs().empty())
    m_bufferScale = wl->outputs().front()->scale;

  // With fractional-scale-v1 + viewporter we draw buffers at the exact
  // size in device pixels (e.g. 1.5x) and tell the compositor the
  // logical size with the viewport, so nothing is resampled. Without
  // them we use integer buffer scales.
  if (wl->viewporter() && wl->fractionalScaleManager()) {
    m_viewport = wp_viewporter_get_viewport(wl->viewporter(), m_surface);
    m_fractionalScale =
      wp_fractional_scale_manager_v1_get_fractional_scale(wl->fractionalScaleManager(), m_surface);
    wp_fractional_scale_v1_add_listener(m_fractionalScale, &g_fractionalScaleListener, this);
    m_scale120 = (wl->outputs().empty() ?
                    uint32_t(m_bufferScale) * 120 :
                    uint32_t(std::lround(wl->outputs().front()->scaleFactor() * 120.0)));
  }
  else {
    wl_surface_set_buffer_scale(m_surface, m_bufferScale);
  }
  m_logicalSize = toLogical(m_size);

  wl->addWindow(this);
  createRole();

  // Wait for the first configure event: the compositor decides the
  // initial size and we cannot attach a buffer before it.
  while (!m_configured) {
    if (wl_display_dispatch(wl->display()) < 0) {
      destroyRole();
      wl->removeWindow(this);
      wl_surface_destroy(m_surface);
      m_surface = nullptr;
      throw WindowCreationException("Lost connection with the Wayland compositor");
    }
  }

  m_constructing = false;
}

WindowWayland::~WindowWayland()
{
  if (Wayland* wl = Wayland::instance())
    wl->removeWindow(this);

  for (auto& buf : m_buffers)
    buf.destroy();

  destroyRole();
  if (m_fractionalScale)
    wp_fractional_scale_v1_destroy(m_fractionalScale);
  if (m_viewport)
    wp_viewport_destroy(m_viewport);
  if (m_surface)
    wl_surface_destroy(m_surface);

  if (Wayland* wl = Wayland::instance())
    wl_display_flush(wl->display());
}

void WindowWayland::createRole()
{
  Wayland* wl = Wayland::instance();

  m_xdgSurface = xdg_wm_base_get_xdg_surface(wl->wmBase(), m_surface);
  xdg_surface_add_listener(m_xdgSurface, &g_xdgSurfaceListener, this);

  m_xdgToplevel = xdg_surface_get_toplevel(m_xdgSurface);
  xdg_toplevel_add_listener(m_xdgToplevel, &g_toplevelListener, this);
  xdg_toplevel_set_app_id(m_xdgToplevel, get_app_id().c_str());
  if (!m_title.empty())
    xdg_toplevel_set_title(m_xdgToplevel, m_title.c_str());

  if (!m_resizable) {
    const gfx::Size logical = toLogical(m_size);
    xdg_toplevel_set_min_size(m_xdgToplevel, logical.w, logical.h);
    xdg_toplevel_set_max_size(m_xdgToplevel, logical.w, logical.h);
  }

  // Ask the compositor to draw the title bar/borders. If it refuses
  // (or doesn't support xdg-decoration) the window is undecorated.
  if (wl->decorationManager()) {
    m_decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(wl->decorationManager(),
                                                                      m_xdgToplevel);
    zxdg_toplevel_decoration_v1_set_mode(m_decoration,
                                         m_borderless ?
                                           ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE :
                                           ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
  }

  // Initial commit without a buffer to get the first configure.
  m_configured = false;
  wl_surface_commit(m_surface);
}

void WindowWayland::destroyRole()
{
  if (m_frameCallback) {
    wl_callback_destroy(m_frameCallback);
    m_frameCallback = nullptr;
  }
  if (m_decoration) {
    zxdg_toplevel_decoration_v1_destroy(m_decoration);
    m_decoration = nullptr;
  }
  if (m_xdgToplevel) {
    xdg_toplevel_destroy(m_xdgToplevel);
    m_xdgToplevel = nullptr;
  }
  if (m_xdgSurface) {
    xdg_surface_destroy(m_xdgSurface);
    m_xdgSurface = nullptr;
  }
}

os::ScreenRef WindowWayland::screen() const
{
  Wayland* wl = Wayland::instance();
  if (wl && !m_enteredOutputs.empty()) {
    const auto& outputs = wl->outputs();
    for (size_t i = 0; i < outputs.size(); ++i) {
      if (outputs[i]->output == m_enteredOutputs.back())
        return make_ref<ScreenWayland>(outputs[i].get(), i == 0);
    }
  }
  return System::instance()->primaryScreen();
}

os::ColorSpaceRef WindowWayland::colorSpace() const
{
  if (auto cs = Window::colorSpace())
    return cs;

  // TODO Use the color-management-v1 protocol
  if (auto system = System::instance())
    return system->makeColorSpace(gfx::ColorSpace::MakeSRGB());

  return nullptr;
}

void WindowWayland::setScale(const int scale)
{
  m_scale = std::max(1, scale);
  onResize(clientSize());
}

void WindowWayland::setVisible(const bool visible)
{
  if (m_visible == visible)
    return;
  m_visible = visible;

  if (!visible) {
    // Unmap the surface. To map it again we have to start over with
    // a new xdg_surface/xdg_toplevel.
    destroyRole();
    wl_surface_attach(m_surface, nullptr, 0, 0);
    wl_surface_commit(m_surface);
    for (auto& buf : m_buffers)
      buf.busy = false;
  }
  else {
    createRole();
  }
  wl_display_flush(Wayland::instance()->display());
}

void WindowWayland::activate()
{
  // TODO Use xdg-activation-v1 (needs a token from another client or
  //      from an input event).
}

void WindowWayland::maximize()
{
  if (m_xdgToplevel)
    xdg_toplevel_set_maximized(m_xdgToplevel);
}

void WindowWayland::minimize()
{
  if (m_xdgToplevel)
    xdg_toplevel_set_minimized(m_xdgToplevel);
}

void WindowWayland::setFullscreen(const bool state)
{
  if (!m_xdgToplevel)
    return;
  if (state)
    xdg_toplevel_set_fullscreen(m_xdgToplevel, nullptr);
  else
    xdg_toplevel_unset_fullscreen(m_xdgToplevel);
}

void WindowWayland::setTitle(const std::string& title)
{
  m_title = title;
  if (m_xdgToplevel)
    xdg_toplevel_set_title(m_xdgToplevel, title.c_str());
}

void WindowWayland::setIcons(const SurfaceList& icons)
{
  // TODO Use xdg-toplevel-icon-v1. Until then the compositor uses
  //      the icon from the .desktop file matching the app_id.
}

gfx::Rect WindowWayland::frame() const
{
  // Wayland clients don't know their position on the screen.
  return gfx::Rect(m_size);
}

void WindowWayland::setFrame(const gfx::Rect& bounds)
{
  // We can only suggest a new size (and only when the window isn't
  // maximized/fullscreen/tiled), the position is chosen by the
  // compositor.
  if (m_maximized || m_fullscreen || bounds.isEmpty())
    return;
  resizeTo(bounds.size());
}

gfx::Rect WindowWayland::contentRect() const
{
  return gfx::Rect(m_size);
}

gfx::Rect WindowWayland::restoredFrame() const
{
  return gfx::Rect(m_restoredSize);
}

void WindowWayland::setTextInput(const bool state, const gfx::Point& screenCaretPos)
{
  g_textInput = state;
  // Windows have their origin at (0, 0), so the "screen" position is
  // the position in the window (buffer pixels).
  if (Wayland* wl = Wayland::instance())
    wl->setTextInput(this, state, screenCaretPos);
}

void WindowWayland::setMousePosition(const gfx::Point& position)
{
  // Not possible on Wayland without pointer-warp-v1 (TODO).
}

bool WindowWayland::setCursor(const NativeCursor cursor)
{
  m_customCursor.reset();
  m_nativeCursorShape = cursor;
  if (Wayland* wl = Wayland::instance())
    wl->updateCursor(this);
  return true;
}

bool WindowWayland::setCursor(const CursorRef& cursor)
{
  if (!cursor)
    return false;
  if (!cursor->nativeHandle())
    return setCursor(NativeCursor::Hidden);

  m_customCursor = cursor;
  if (Wayland* wl = Wayland::instance())
    wl->updateCursor(this);
  return true;
}

void WindowWayland::performWindowAction(const WindowAction action, const Event* ev)
{
  Wayland* wl = Wayland::instance();
  if (!wl || !m_xdgToplevel || !wl->seat())
    return;

  const uint32_t serial = wl->lastInputSerial();
  uint32_t edges = 0;

  switch (action) {
    case WindowAction::Cancel: return;
    case WindowAction::Move:
      xdg_toplevel_move(m_xdgToplevel, wl->seat(), serial);
      wl_display_flush(wl->display());
      return;
    case WindowAction::ResizeFromTopLeft:     edges = XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT; break;
    case WindowAction::ResizeFromTop:         edges = XDG_TOPLEVEL_RESIZE_EDGE_TOP; break;
    case WindowAction::ResizeFromTopRight:    edges = XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT; break;
    case WindowAction::ResizeFromLeft:        edges = XDG_TOPLEVEL_RESIZE_EDGE_LEFT; break;
    case WindowAction::ResizeFromRight:       edges = XDG_TOPLEVEL_RESIZE_EDGE_RIGHT; break;
    case WindowAction::ResizeFromBottomLeft:  edges = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT; break;
    case WindowAction::ResizeFromBottom:      edges = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM; break;
    case WindowAction::ResizeFromBottomRight: edges = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT; break;
  }

  xdg_toplevel_resize(m_xdgToplevel, wl->seat(), serial, edges);
  wl_display_flush(wl->display());
}

double WindowWayland::scaleFactor() const
{
  if (isFractional())
    return double(m_scale120) / 120.0;
  return double(m_bufferScale);
}

int WindowWayland::cursorScale() const
{
  return std::max(1, int(std::ceil(scaleFactor())));
}

gfx::Size WindowWayland::toPhysical(const gfx::Size& logical) const
{
  if (isFractional()) {
    // Rounding as described by fractional-scale-v1
    const double f = scaleFactor();
    return gfx::Size(int(std::lround(logical.w * f)), int(std::lround(logical.h * f)));
  }
  return gfx::Size(logical.w * m_bufferScale, logical.h * m_bufferScale);
}

gfx::Size WindowWayland::toLogical(const gfx::Size& physical) const
{
  if (isFractional()) {
    const double f = scaleFactor();
    return gfx::Size(std::max(1, int(std::lround(physical.w / f))),
                     std::max(1, int(std::lround(physical.h / f))));
  }
  return gfx::Size(std::max(1, physical.w / m_bufferScale),
                   std::max(1, physical.h / m_bufferScale));
}

gfx::Point WindowWayland::surfaceToBuffer(const int32_t fixedX, const int32_t fixedY) const
{
  const double f = scaleFactor();
  return gfx::Point(int(wl_fixed_to_double(fixedX) * f), int(wl_fixed_to_double(fixedY) * f));
}

gfx::Point WindowWayland::surfaceToLaf(const int32_t fixedX, const int32_t fixedY) const
{
  const gfx::Point pt = surfaceToBuffer(fixedX, fixedY);
  return gfx::Point(pt.x / m_scale, pt.y / m_scale);
}

bool WindowWayland::isDoubleClickEvent(const Event& event) const
{
  const gfx::Point currentPos = event.position();
  return (m_doubleClickButton == event.button() &&
          base::current_tick() - m_doubleClickTick < LAF_WL_DOUBLE_CLICK_TIMEOUT &&
          std::abs(currentPos.x - m_doubleClickStartPos.x) < kDoubleClickThreshold &&
          std::abs(currentPos.y - m_doubleClickStartPos.y) < kDoubleClickThreshold);
}

void WindowWayland::queueMouseEvent(Event& ev)
{
  switch (ev.type()) {
    case Event::MouseDown:
      if (isDoubleClickEvent(ev)) {
        ev.setType(Event::MouseDoubleClick);
        m_doubleClickButton = Event::NoneButton;
      }
      else {
        m_doubleClickButton = ev.button();
        m_doubleClickTick = base::current_tick();
        m_doubleClickStartPos = ev.position();
      }
      break;
    case Event::MouseMove:
      if (m_doubleClickButton != Event::NoneButton) {
        const gfx::Point pos = ev.position();
        if (std::abs(pos.x - m_doubleClickStartPos.x) >= kDoubleClickThreshold ||
            std::abs(pos.y - m_doubleClickStartPos.y) >= kDoubleClickThreshold) {
          m_doubleClickButton = Event::NoneButton;
        }
      }
      break;
    default: break;
  }
  queueEvent(ev);
}

// ---------------------------------------------------------------------
// Scale

void WindowWayland::onSurfaceEnter(wl_output* output)
{
  if (std::find(m_enteredOutputs.begin(), m_enteredOutputs.end(), output) ==
      m_enteredOutputs.end()) {
    m_enteredOutputs.push_back(output);
  }
  updateBufferScale();
}

void WindowWayland::onSurfaceLeave(wl_output* output)
{
  auto it = std::find(m_enteredOutputs.begin(), m_enteredOutputs.end(), output);
  if (it != m_enteredOutputs.end())
    m_enteredOutputs.erase(it);
  updateBufferScale();
}

void WindowWayland::onPreferredBufferScale(const int32_t scale)
{
  m_preferredBufferScale = std::max(1, scale);
  updateBufferScale();
}

void WindowWayland::onFractionalScale(const uint32_t scale120)
{
  if (scale120 == 0 || scale120 == m_scale120)
    return;

  // Keep the same logical size with the new scale.
  m_scale120 = scale120;
  applyLogicalSize();

  if (Wayland* wl = Wayland::instance())
    wl->updateCursor(this);
}

void WindowWayland::applyLogicalSize()
{
  const gfx::Size logical = m_logicalSize;
  resizeTo(toPhysical(logical));
  m_logicalSize = logical;
  // The viewport destination changes even if the buffer size doesn't.
  m_needsCommit = true;
  requestPresent();
}

void WindowWayland::updateBufferScale()
{
  // The fractional scale (if available) replaces the integer one.
  if (isFractional())
    return;

  int scale = m_preferredBufferScale;

  // Before wl_surface v6 we use the highest scale of the outputs the
  // surface is on.
  if (scale == 0) {
    Wayland* wl = Wayland::instance();
    scale = 1;
    for (wl_output* output : m_enteredOutputs) {
      if (OutputWayland* out = wl->outputFromWlOutput(output))
        scale = std::max(scale, out->scale);
    }
    if (m_enteredOutputs.empty())
      scale = m_bufferScale;
  }

  if (scale == m_bufferScale)
    return;

  // Keep the same logical size with the new buffer scale.
  m_bufferScale = scale;
  wl_surface_set_buffer_scale(m_surface, m_bufferScale);
  applyLogicalSize();

  if (Wayland* wl = Wayland::instance())
    wl->updateCursor(this);
}

// ---------------------------------------------------------------------
// Configure

void WindowWayland::onToplevelConfigure(const int32_t width,
                                        const int32_t height,
                                        const std::vector<uint32_t>& states)
{
  m_pendingSize = gfx::Size(width, height);
  m_pendingMaximized = false;
  m_pendingFullscreen = false;
  m_pendingActivated = false;
  m_pendingSuspended = false;
  for (const uint32_t state : states) {
    switch (state) {
      case XDG_TOPLEVEL_STATE_MAXIMIZED:  m_pendingMaximized = true; break;
      case XDG_TOPLEVEL_STATE_FULLSCREEN: m_pendingFullscreen = true; break;
      case XDG_TOPLEVEL_STATE_ACTIVATED:  m_pendingActivated = true; break;
#ifdef XDG_TOPLEVEL_STATE_SUSPENDED_SINCE_VERSION
      case XDG_TOPLEVEL_STATE_SUSPENDED: m_pendingSuspended = true; break;
#endif
    }
  }
}

void WindowWayland::onXdgSurfaceConfigure(const uint32_t serial)
{
  xdg_surface_ack_configure(m_xdgSurface, serial);

  const bool wasNormal = (!m_maximized && !m_fullscreen);
  m_maximized = m_pendingMaximized;
  m_fullscreen = m_pendingFullscreen;
  m_activated = m_pendingActivated;
  m_suspended = m_pendingSuspended;

  if (wasNormal && (m_maximized || m_fullscreen))
    m_restoredSize = m_size;

  // A 0x0 size means "choose your own size".
  gfx::Size newSize = m_size;
  gfx::Size newLogical = m_logicalSize;
  if (m_pendingSize.w > 0 && m_pendingSize.h > 0) {
    newLogical = m_pendingSize;
    newSize = toPhysical(newLogical);
  }
  else if (!m_maximized && !m_fullscreen && (m_restoredSize.w > 0 && m_restoredSize.h > 0)) {
    newSize = m_restoredSize;
    newLogical = toLogical(newSize);
  }

  const bool firstConfigure = !m_configured;
  m_configured = true;

  if (m_constructing) {
    // Don't call virtual functions from the constructor (resizeTo()
    // doesn't call onResize() in this case). The size is used when
    // the derived class creates its surface.
    resizeTo(newSize);
    m_logicalSize = newLogical;
    return;
  }

  const bool logicalChanged = (newLogical != m_logicalSize);
  if (newSize != m_size) {
    resizeTo(newSize);
    m_logicalSize = newLogical;
    m_needsCommit = true;
    requestPresent();
  }
  else if (logicalChanged) {
    m_logicalSize = newLogical;
    m_needsCommit = true;
    requestPresent();
  }
  else if (firstConfigure) {
    // Mapped again after setVisible(true): repaint everything.
    for (auto& buf : m_buffers)
      buf.stale = gfx::Region(gfx::Rect(buf.size()));
    m_damage = gfx::Region(gfx::Rect(m_size));
    requestPresent();
  }
  else {
    // An ack must be followed by a commit.
    m_needsCommit = true;
    requestPresent();
  }
}

void WindowWayland::onToplevelClose()
{
  Event ev;
  ev.setType(Event::CloseWindow);
  queueEvent(ev);
}

void WindowWayland::resizeTo(const gfx::Size& size)
{
  gfx::Size sz(std::max(1, size.w), std::max(1, size.h));
  if (!isFractional()) {
    // The buffer size must be a multiple of the buffer scale.
    sz.w = std::max(m_bufferScale, sz.w - sz.w % m_bufferScale);
    sz.h = std::max(m_bufferScale, sz.h - sz.h % m_bufferScale);
  }
  // Callers that know the exact logical size overwrite this.
  m_logicalSize = toLogical(sz);
  if (sz == m_size && !m_constructing)
    return;

  m_size = sz;
  if (!m_maximized && !m_fullscreen)
    m_restoredSize = m_size;

  if (!m_constructing)
    onResize(m_size);

  // The whole window must be painted again with the new size.
  m_damage = gfx::Region(gfx::Rect(m_size));
}

// ---------------------------------------------------------------------
// Painting

void WindowWayland::invalidateRegion(const gfx::Region& rgn)
{
  const gfx::Rect bounds(m_size);
  for (const gfx::Rect& rc : rgn) {
    gfx::Rect r(rc.x * m_scale, rc.y * m_scale, rc.w * m_scale, rc.h * m_scale);
    r &= bounds;
    if (r.isEmpty())
      continue;
    const gfx::Region rr(r);
    m_damage |= rr;
    for (auto& buf : m_buffers) {
      if (buf.buffer())
        buf.stale |= rr;
    }
  }
  requestPresent();
}

void WindowWayland::requestPresent()
{
  // Wait for the frame callback: the compositor tells us when it's a
  // good time to draw the next frame. This also throttles the drawing
  // to the monitor refresh rate.
  if (m_frameCallback || !m_configured || !m_xdgSurface)
    return;
  if (m_damage.isEmpty() && !m_needsCommit)
    return;
  present();
}

ShmBuffer* WindowWayland::acquireBuffer()
{
  Wayland* wl = Wayland::instance();
  const uint32_t format = (m_transparent ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888);

  // Reuse a free buffer of the right size.
  for (auto& buf : m_buffers) {
    if (buf.buffer() && !buf.busy && buf.size() == m_size && buf.format() == format)
      return &buf;
  }

  // Recreate a free buffer (wrong size or not yet created).
  for (auto& buf : m_buffers) {
    if (!buf.busy) {
      if (!buf.create(wl->shm(), m_size, format))
        return nullptr;
      buf.onRelease = [this] { requestPresent(); };
      return &buf;
    }
  }

  // All buffers are in use by the compositor.
  return nullptr;
}

void WindowWayland::present()
{
  if (m_size.w <= 0 || m_size.h <= 0)
    return;

  ShmBuffer* buf = acquireBuffer();
  if (!buf)
    return; // We'll try again when a buffer is released

  // Copy the pixels that this buffer is missing.
  buf->stale &= gfx::Region(gfx::Rect(m_size));
  for (const gfx::Rect& rc : buf->stale)
    onPaint(buf->data(), buf->stride(), buf->size(), rc);
  buf->stale.clear();

  if (m_viewport)
    wp_viewport_set_destination(m_viewport, m_logicalSize.w, m_logicalSize.h);
  wl_surface_attach(m_surface, buf->buffer(), 0, 0);
  for (const gfx::Rect& rc : m_damage)
    wl_surface_damage_buffer(m_surface, rc.x, rc.y, rc.w, rc.h);
  m_damage.clear();

  m_frameCallback = wl_surface_frame(m_surface);
  wl_callback_add_listener(m_frameCallback, &g_frameListener, this);

  wl_surface_commit(m_surface);
  buf->busy = true;
  m_needsCommit = false;

  wl_display_flush(Wayland::instance()->display());
}

void WindowWayland::onFrameDone()
{
  if (m_frameCallback) {
    wl_callback_destroy(m_frameCallback);
    m_frameCallback = nullptr;
  }
  requestPresent();
}

} // namespace os
