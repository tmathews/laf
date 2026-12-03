// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_WINDOW_INCLUDED
#define OS_WAYLAND_WINDOW_INCLUDED
#pragma once

#include "base/time.h"
#include "gfx/point.h"
#include "gfx/rect.h"
#include "gfx/region.h"
#include "gfx/size.h"
#include "os/event.h"
#include "os/native_cursor.h"
#include "os/screen.h"
#include "os/wayland/shm_buffer.h"
#include "os/window.h"
#include "os/window_spec.h"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <sys/types.h>
#include <vector>

struct wl_callback;
struct wl_output;
struct wl_surface;
struct xdg_surface;
struct xdg_toplevel;
struct zxdg_toplevel_decoration_v1;
struct xdg_dialog_v1;
struct zwp_linux_dmabuf_feedback_v1;
struct xdg_popup;
struct xdg_positioner;
struct wp_fractional_scale_v1;
struct wp_viewport;

namespace os {

class WindowSpec;

// A native Wayland window: wl_surface + xdg_surface + xdg_toplevel.
//
// Sizes and positions given to/returned by laf are in buffer pixels
// (physical pixels). Wayland gives us surface-local coordinates in
// logical units, which are multiplied by bufferScale() to get buffer
// pixels. The laf scale() (e.g. Aseprite's "Screen Scaling") is
// applied on top of that, as on the other platforms.
class WindowWayland : public Window {
public:
  WindowWayland(const WindowSpec& spec);
  ~WindowWayland();

  os::ScreenRef screen() const override;
  os::ColorSpaceRef colorSpace() const override;
  int scale() const override { return m_scale; }
  void setScale(int scale) override;
  bool isVisible() const override { return m_visible; }
  void setVisible(bool visible) override;
  void activate() override;
  void maximize() override;
  void minimize() override;
  bool isMaximized() const override { return m_maximized; }
  bool isMinimized() const override { return m_suspended; }
  bool isTransparent() const override { return m_transparent; }
  bool isFullscreen() const override { return m_fullscreen; }
  void setFullscreen(bool state) override;
  void setTitle(const std::string& title) override;
  void setIcons(const SurfaceList& icons) override;
  gfx::Rect frame() const override;
  void setFrame(const gfx::Rect& bounds) override;
  gfx::Rect contentRect() const override;
  gfx::Rect restoredFrame() const override;
  std::string title() const override { return m_title; }
  gfx::Size clientSize() const { return m_size; }
  void captureMouse() override {}
  void releaseMouse() override {}
  void setMousePosition(const gfx::Point& position) override;
  void invalidateRegion(const gfx::Region& rgn) override;
  bool setCursor(NativeCursor cursor) override;
  bool setCursor(const CursorRef& cursor) override;
  void performWindowAction(WindowAction action, const Event* event) override;
  NativeHandle nativeHandle() const override { return (NativeHandle)m_surface; }

  void setTextInput(bool state, const gfx::Point& screenCaretPos = {});
  static bool textInput() { return g_textInput; }

  // Used by the Wayland seat code (wayland.cpp)
  wl_surface* wlSurface() const { return m_surface; }
  // Buffer pixels per logical (surface) unit. Fractional when the
  // compositor supports fractional-scale-v1 + viewporter.
  double scaleFactor() const;
  // Integer scale for the cursor images.
  int cursorScale() const;
  gfx::Point surfaceToBuffer(int32_t fixedX, int32_t fixedY) const;
  // Position in the coordinate space of our top-level window (popups
  // have an origin inside it, top-levels have their origin at 0,0).
  gfx::Point surfaceToScreen(int32_t fixedX, int32_t fixedY) const;
  gfx::Point surfaceToLaf(int32_t fixedX, int32_t fixedY) const;
  void queueMouseEvent(Event& ev);
  bool hasCustomCursor() const { return m_customCursor != nullptr; }
  const CursorRef& customCursor() const { return m_customCursor; }
  NativeCursor nativeCursorShape() const { return m_nativeCursorShape; }

  // Used when something else (a Vulkan swapchain) commits the
  // buffers of our wl_surface instead of our wl_shm buffers.
  void setExternalPresenter(bool state);
  bool hasExternalPresenter() const { return m_externalPresenter; }
  // Must be called before the external presenter commits a frame
  // (sets the viewport destination with fractional scales).
  void prepareExternalCommit();

  // First top-level window (it decides where we render with GPU)
  // True when the window has its first frame on screen
  bool isMapped() const { return m_mapped || !m_visible; }

  bool isMainWindowCandidate() const { return m_kind == WindowSpec::Kind::Normal && !m_parent; }

  // The compositor wants us to render on another GPU (DRM device
  // number). Called after a batch of events.
  virtual void onGpuChanged(dev_t gpu) {}

  // Listener callbacks
  void onSurfaceEnter(wl_output* output);
  void onSurfaceLeave(wl_output* output);
  void onPreferredBufferScale(int32_t scale);
  void onFractionalScale(uint32_t scale120);
  void onXdgSurfaceConfigure(uint32_t serial);
  void onToplevelConfigure(int32_t width, int32_t height, const std::vector<uint32_t>& states);
  void onToplevelClose();
  void onPopupConfigure(int32_t x, int32_t y, int32_t width, int32_t height);
  void onPopupDone();
  void onFrameDone();

protected:
  // Paints the given rectangle "rc" (in buffer pixels) into the
  // buffer pixels (32bpp, BGRA in memory).
  virtual void onPaint(uint8_t* pixels,
                       int stride,
                       const gfx::Size& bufferSize,
                       const gfx::Rect& rc) = 0;
  virtual void onResize(const gfx::Size& sz) = 0;

private:
  void createRole();
  void destroyRole();
  bool wantsPopupRole() const;
  xdg_positioner* makePositioner(const gfx::Rect& screenRect) const;
  WindowWayland* rootToplevel();

public:
  bool isFractional() const { return m_viewport != nullptr; }
  uint32_t scale120() const { return m_scale120; }

  // Origin of our top-level window in the virtual screen space (0,0
  // for the main window, far away for other top-levels).
  gfx::Point rootToplevelOrigin() const;

private:
  // Distance between the virtual origins of our top-level windows
  static constexpr int kVirtualOriginSpacing = 1 << 16;
  gfx::Size toPhysical(const gfx::Size& logical) const;
  gfx::Size toLogical(const gfx::Size& physical) const;
  void updateBufferScale();
  void applyLogicalSize();
  void resizeTo(const gfx::Size& size);
  void requestPresent();
  void present();
  ShmBuffer* acquireBuffer();
  bool isDoubleClickEvent(const Event& event) const;

  wl_surface* m_surface = nullptr;
  xdg_surface* m_xdgSurface = nullptr;
  xdg_toplevel* m_xdgToplevel = nullptr;
  xdg_popup* m_xdgPopup = nullptr;
  xdg_dialog_v1* m_xdgDialog = nullptr;
  zxdg_toplevel_decoration_v1* m_decoration = nullptr;
  wp_viewport* m_viewport = nullptr;
  wp_fractional_scale_v1* m_fractionalScale = nullptr;
  wl_callback* m_frameCallback = nullptr;

  std::array<ShmBuffer, 3> m_buffers;
  // Buffers of the icon (they must not change after set_icon)
  std::vector<std::unique_ptr<ShmBuffer>> m_iconBuffers;
  gfx::Region m_damage; // Damage since the last commit (buffer pixels)
  bool m_needsCommit = false;
  bool m_externalPresenter = false;
  zwp_linux_dmabuf_feedback_v1* m_dmabufFeedback = nullptr;
  std::unique_ptr<struct WindowFeedbackState> m_feedbackState;

  std::string m_title;
  std::vector<wl_output*> m_enteredOutputs;
  int m_scale;
  int m_bufferScale = 1;
  int m_preferredBufferScale = 0; // 0 = not sent by the compositor
  uint32_t m_scale120 = 120;      // Fractional scale (in 120ths)
  gfx::Size m_logicalSize;        // Surface size in logical units
  gfx::Size m_size;               // In buffer pixels
  gfx::Size m_restoredSize;       // Size before maximize/fullscreen
  gfx::Size m_pendingSize;        // From the last xdg_toplevel.configure (logical)
  bool m_configured = false;
  bool m_mapped = false; // A buffer was committed after the role was created
  bool m_constructing = true;
  bool m_visible = true;
  bool m_maximized = false;
  bool m_fullscreen = false;
  bool m_activated = false;
  bool m_suspended = false;
  bool m_pendingMaximized = false;
  bool m_pendingFullscreen = false;
  bool m_pendingActivated = false;
  bool m_pendingSuspended = false;
  bool m_transparent = false;
  bool m_borderless = false;
  bool m_modal = false;
  WindowSpec::Kind m_kind = WindowSpec::Kind::Normal;
  gfx::Rect m_popupAnchor; // In screen coordinates (WindowSpec::popupAnchor())
  WindowSpec::PopupSide m_popupSide = WindowSpec::PopupSide::NoAnchor;
  WindowWayland* m_parent = nullptr;
  std::vector<WindowWayland*> m_popupChildren;
  gfx::Point m_origin;          // Origin in the top-level window (buffer pixels)
  gfx::Point m_requestedOrigin; // Position asked by the app (for popups)
  bool m_resizable = true;

  NativeCursor m_nativeCursorShape = NativeCursor::Arrow;
  CursorRef m_customCursor;

  // Double-click info
  Event::MouseButton m_doubleClickButton = Event::NoneButton;
  base::tick_t m_doubleClickTick = 0;
  gfx::Point m_doubleClickStartPos;
  static constexpr int kDoubleClickThreshold = 8; // Pixels

  static bool g_textInput;
};

} // namespace os

#endif
