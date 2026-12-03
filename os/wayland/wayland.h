// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_WAYLAND_INCLUDED
#define OS_WAYLAND_WAYLAND_INCLUDED
#pragma once

#include "gfx/point.h"
#include "os/event.h"
#include "os/keys.h"
#include "os/native_cursor.h"

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <sys/types.h>
#include <vector>

struct wl_buffer;
struct wl_compositor;
struct zwp_tablet_manager_v2;
struct zwp_tablet_tool_v2;
struct wl_data_device_manager;
struct wl_cursor_theme;
struct wl_display;
struct wl_keyboard;
struct wl_output;
struct wl_pointer;
struct wl_registry;
struct wl_seat;
struct wl_shm;
struct wl_surface;
struct xdg_wm_base;
struct xkb_compose_state;
struct xkb_compose_table;
struct xkb_context;
struct zwp_text_input_manager_v3;
struct xkb_keymap;
struct xkb_state;
struct zxdg_decoration_manager_v1;
struct zxdg_output_manager_v1;
struct zwp_linux_dmabuf_v1;
struct zwp_linux_dmabuf_feedback_v1;
struct xdg_wm_dialog_v1;
struct xdg_toplevel_icon_manager_v1;
struct xdg_activation_v1;
struct zwp_pointer_gestures_v1;
struct zwp_pointer_gesture_pinch_v1;
struct wl_touch;
struct zxdg_output_v1;
struct wp_cursor_shape_manager_v1;
struct wp_cursor_shape_device_v1;
struct wp_fractional_scale_manager_v1;
struct wp_viewporter;
struct wp_viewport;

namespace os {

class CursorWayland;
class DataDeviceWayland;
class TabletWayland;
class TextInputWayland;
class WindowWayland;

// A wl_output as advertised by the compositor.
struct OutputWayland {
  wl_output* output = nullptr;
  zxdg_output_v1* xdgOutput = nullptr;
  uint32_t globalName = 0;
  int scale = 1;
  int width = 0; // Current mode size in pixels
  int height = 0;
  int logicalWidth = 0; // Size in logical units (from xdg-output)
  int logicalHeight = 0;
  std::string name;

  // Desktop scaling of this output (can be fractional, e.g. 1.5).
  double scaleFactor() const;
};

// Connection to the Wayland compositor and the global objects bound
// from it. There is at most one instance.
//
// The connection is opened lazily, the first time a window or a
// screen is requested, so programs that never open a window (e.g. a
// CLI/batch mode) work without a compositor.
class Wayland {
public:
  // Returns the connection, or nullptr if connect() wasn't called
  // yet or it failed.
  static Wayland* instance();

  // Connects to the compositor (only the first call does the work).
  // Returns nullptr if there is no compositor available or it lacks
  // a required global (wl_compositor, wl_shm, xdg_wm_base).
  static Wayland* connect();

  // Destroys the connection (called when the os::System is
  // destroyed).
  static void disconnect();

  ~Wayland();

  wl_display* display() const { return m_display; }
  wl_compositor* compositor() const { return m_compositor; }
  wl_shm* shm() const { return m_shm; }
  xdg_wm_base* wmBase() const { return m_wmBase; }
  wl_seat* seat() const { return m_seat; }
  wl_data_device_manager* dataDeviceManager() const { return m_dataDeviceManager; }
  zxdg_decoration_manager_v1* decorationManager() const { return m_decorationManager; }
  wp_viewporter* viewporter() const { return m_viewporter; }
  xdg_wm_dialog_v1* dialogManager() const { return m_dialogManager; }
  xdg_toplevel_icon_manager_v1* iconManager() const { return m_iconManager; }

  // Asks the compositor to activate (focus) the window with
  // xdg-activation (using the serial of our last input event).
  void activateWindow(WindowWayland* window);
  void onActivationToken(void* request, const char* token);
  void requestActivationToken(WindowWayland* window);

  // Touchpad pinch gestures
  void onPinchBegin(uint32_t serial, wl_surface* surface);
  void onPinchUpdate(int32_t scale);

  // Touch screens (the first touch point is used as the mouse)
  void onTouchDown(uint32_t serial, wl_surface* surface, int32_t id, int32_t x, int32_t y);
  void onTouchUp(uint32_t serial, int32_t id);
  void onTouchMotion(int32_t id, int32_t x, int32_t y);
  void onTouchCancel();
  zwp_linux_dmabuf_v1* dmabuf() const { return m_dmabuf; }

  // GPU (DRM device number) where our windows should render, from the
  // compositor's dmabuf feedback (the main window's surface feedback,
  // or the default feedback). 0 if unknown.
  dev_t preferredGpu() const;

  // A window received a new main device in its dmabuf feedback.
  void onWindowMainDevice(WindowWayland* window, dev_t device);
  void onDefaultMainDevice(dev_t device);
  wp_fractional_scale_manager_v1* fractionalScaleManager() const
  {
    return m_fractionalScaleManager;
  }

  // File descriptor of the display connection (to poll() it).
  int fd() const;

  // Called after dispatching a batch of events.
  void afterDispatch();

  // The connection is broken (the compositor closed it, e.g. after a
  // protocol error): logs why and ends the process.
  [[noreturn]] void connectionLost();

  // timerfd used to generate key-repeat events.
  int repeatFd() const { return m_repeatFd; }
  void handleRepeatTimer();

  // Windows
  void addWindow(WindowWayland* window);
  void removeWindow(WindowWayland* window);
  WindowWayland* windowFromSurface(wl_surface* surface) const;

  // Outputs
  const std::vector<std::unique_ptr<OutputWayland>>& outputs() const { return m_outputs; }

  // Virtual origins of our top-level windows other than (0,0) (see
  // WindowWayland), where apps can find a copy of the screens.
  std::vector<gfx::Point> virtualOrigins() const;
  OutputWayland* outputFromWlOutput(wl_output* output) const;

  // Keyboard state
  bool isKeyPressed(KeyScancode scancode) const;
  KeyModifiers keyModifiers() const;

  // Serial of the latest input event (button press/key press), used
  // to start interactive moves/resizes.
  uint32_t lastInputSerial() const { return m_lastInputSerial; }
  void setLastInputSerial(uint32_t serial) { m_lastInputSerial = serial; }

  // A text field got/lost the focus (enables dead keys/compose and
  // the input method).
  void setTextInput(WindowWayland* window, bool state, const gfx::Point& caretPos);

  // Last known pointer position in buffer pixels of the window
  // that has (or had) the pointer. As windows have their origin at
  // (0, 0), this is the "screen" position for laf.
  gfx::Point pointerPosition() const;

  // Updates the pointer cursor (and the tablet tools cursors) if the
  // given window has the pointer focus.
  void updateCursor(WindowWayland* window);

  // Where a cursor is set: the pointer or a tablet tool.
  struct CursorTarget {
    wl_pointer* pointer = nullptr;
    zwp_tablet_tool_v2* tool = nullptr;
    wp_cursor_shape_device_v1* shapeDevice = nullptr;
    wl_surface* surface = nullptr; // Surface for the cursor image
    wp_viewport* viewport = nullptr; // Its viewport (if there is a viewporter)
    uint32_t serial = 0;
  };
  void applyCursor(WindowWayland* window, const CursorTarget& target);
  wp_cursor_shape_manager_v1* cursorShapeManager() const { return m_cursorShapeManager; }

  // Used by tablet tools to update the position returned by
  // pointerPosition().
  void setLastPointerPosition(WindowWayland* window, int32_t x, int32_t y);

  // Called when the window is being destroyed and has the
  // pointer/keyboard focus.
  void forgetWindowFocus(WindowWayland* window);

  // Listener callbacks (public only to be accessed from the C
  // listener tables in wayland.cpp).
  void onGlobal(wl_registry* registry, uint32_t name, const char* interface, uint32_t version);
  void onGlobalRemove(uint32_t name);
  void createXdgOutput(OutputWayland* out);
  void onSeatCapabilities(uint32_t caps);

  void onPointerEnter(uint32_t serial, wl_surface* surface, int32_t x, int32_t y);
  void onPointerLeave(uint32_t serial, wl_surface* surface);
  void onPointerMotion(int32_t x, int32_t y);
  void onPointerButton(uint32_t serial, uint32_t button, uint32_t state);
  void onPointerAxis(uint32_t axis, int32_t value);
  void onPointerAxisSource(uint32_t source);
  void onPointerAxisValue120(uint32_t axis, int32_t value120);
  void onPointerAxisDiscrete(uint32_t axis, int32_t discrete);
  void onPointerFrame();

  void onKeyboardKeymap(uint32_t format, int fd, uint32_t size);
  void onKeyboardEnter(uint32_t serial, wl_surface* surface, const std::vector<uint32_t>& keys);
  void onKeyboardLeave(uint32_t serial, wl_surface* surface);
  void onKeyboardKey(uint32_t serial, uint32_t key, uint32_t state);
  void onKeyboardModifiers(uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group);
  void onKeyboardRepeatInfo(int32_t rate, int32_t delay);

private:
  Wayland();
  bool init();

  void releasePointer();
  void releaseKeyboard();
  void queueKeyEvent(Event::Type type,
                     uint32_t keycode,
                     int repeat,
                     int unicodeChar = -1,
                     bool deadKey = false);
  bool handleCompose(uint32_t keycode, uint32_t keysym);
  void resetCompose();
  void stopRepeat();
  void setTargetSurface(const CursorTarget& target,
                        wl_surface* surface,
                        int32_t hotspotX,
                        int32_t hotspotY);
  bool setThemeCursor(const CursorTarget& target, NativeCursor cursor, int scale);
  void setCustomCursor(const CursorTarget& target,
                       CursorWayland* cursor,
                       const WindowWayland* window);

  wl_display* m_display = nullptr;
  wl_registry* m_registry = nullptr;
  wl_compositor* m_compositor = nullptr;
  wl_shm* m_shm = nullptr;
  xdg_wm_base* m_wmBase = nullptr;
  wl_seat* m_seat = nullptr;
  uint32_t m_seatVersion = 0;
  zxdg_decoration_manager_v1* m_decorationManager = nullptr;
  wl_data_device_manager* m_dataDeviceManager = nullptr;
  zwp_tablet_manager_v2* m_tabletManager = nullptr;
  std::unique_ptr<TabletWayland> m_tablet;
  std::unique_ptr<DataDeviceWayland> m_dataDevice;
  wp_cursor_shape_manager_v1* m_cursorShapeManager = nullptr;
  wp_viewporter* m_viewporter = nullptr;
  xdg_wm_dialog_v1* m_dialogManager = nullptr;
  xdg_toplevel_icon_manager_v1* m_iconManager = nullptr;
  xdg_activation_v1* m_activation = nullptr;
  struct ActivationRequest {
    void* token = nullptr; // xdg_activation_token_v1*
    WindowWayland* window = nullptr;
  };
  std::vector<std::unique_ptr<ActivationRequest>> m_activationRequests;
  WindowWayland* m_pendingActivation = nullptr;
  zwp_pointer_gestures_v1* m_gestures = nullptr;
  zwp_pointer_gesture_pinch_v1* m_pinch = nullptr;
  WindowWayland* m_pinchWindow = nullptr;
  double m_pinchScale = 1.0;
  wl_touch* m_touch = nullptr;
  WindowWayland* m_touchWindow = nullptr;
  int32_t m_touchId = -1; // Touch point used as the mouse
  zwp_linux_dmabuf_v1* m_dmabuf = nullptr;
  zwp_linux_dmabuf_feedback_v1* m_defaultFeedback = nullptr;
  dev_t m_defaultMainDevice = 0;
  dev_t m_mainWindowDevice = 0;
  dev_t m_currentGpu = 0; // Last GPU notified to windows
  bool m_gpuChanged = false;
  WindowWayland* m_mainWindow = nullptr;
  zxdg_output_manager_v1* m_xdgOutputManager = nullptr;
  wp_fractional_scale_manager_v1* m_fractionalScaleManager = nullptr;
  std::vector<std::unique_ptr<OutputWayland>> m_outputs;

  std::set<WindowWayland*> m_windows;

  // Pointer
  wl_pointer* m_pointer = nullptr;
  wp_cursor_shape_device_v1* m_cursorShapeDevice = nullptr;
  WindowWayland* m_pointerFocus = nullptr;
  WindowWayland* m_lastPointerWindow = nullptr;
  uint32_t m_pointerEnterSerial = 0;
  int32_t m_pointerX = 0; // wl_fixed_t surface-local coordinates
  int32_t m_pointerY = 0;
  // Accumulated axis data for the current wl_pointer.frame
  struct {
    bool hasValue120 = false;
    bool hasDiscrete = false;
    bool hasContinuous = false;
    uint32_t source = 0;
    double value[2] = { 0.0, 0.0 };
    int value120[2] = { 0, 0 };
  } m_axis;
  int m_value120Remainder[2] = { 0, 0 };
  double m_preciseRemainder[2] = { 0.0, 0.0 };
  wl_surface* m_cursorSurface = nullptr;
  wp_viewport* m_cursorViewport = nullptr;
  wl_cursor_theme* m_cursorTheme = nullptr;
  int m_cursorThemeScale = 0;

  // Keyboard
  wl_keyboard* m_keyboard = nullptr;
  WindowWayland* m_keyboardFocus = nullptr;
  xkb_context* m_xkbContext = nullptr;
  xkb_keymap* m_xkbKeymap = nullptr;
  xkb_state* m_xkbState = nullptr;
  xkb_compose_table* m_composeTable = nullptr;
  xkb_compose_state* m_composeState = nullptr;
  bool m_textInput = false;
  zwp_text_input_manager_v3* m_textInputManager = nullptr;
  std::unique_ptr<TextInputWayland> m_textInputIME;
  std::set<KeyScancode> m_pressedScancodes;
  bool m_spaceBarIsPressed = false;
  int32_t m_repeatRate = 25;   // Keys per second
  int32_t m_repeatDelay = 600; // Milliseconds
  int m_repeatFd = -1;
  uint32_t m_repeatKey = 0;

  uint32_t m_lastInputSerial = 0;
  bool m_appFocus = false;
  bool m_checkAppFocus = false;
};

} // namespace os

#endif
