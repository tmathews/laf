// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/wayland.h"

#include "base/debug.h"
#include "base/log.h"
#include "base/string.h"
#include "os/event_queue.h"
#include "os/wayland/cursor.h"
#include "os/wayland/data_device.h"
#include "os/wayland/keys.h"
#include "os/wayland/tablet.h"
#include "os/wayland/text_input.h"
#include "os/wayland/window.h"
#if LAF_WAYLAND_VULKAN
  #include "os/wayland/vulkan.h"
#endif

#include "cursor-shape-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "linux-dmabuf-v1-client-protocol.h"
#include "pointer-gestures-unstable-v1-client-protocol.h"
#include "tablet-v2-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-dialog-v1-client-protocol.h"
#include "xdg-output-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"
#include "xdg-toplevel-icon-v1-client-protocol.h"

#include <linux/input-event-codes.h>
#include <sys/mman.h>
#include <sys/timerfd.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon-compose.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <sys/sysmacros.h>

#define KEY_TRACE(...) // TRACE(__VA_ARGS__)

namespace os {

namespace {

Wayland* g_instance = nullptr;
bool g_connectFailed = false;

// Versions we know how to use. We bind min(advertised, ours).
constexpr uint32_t kCompositorVersion = 6; // wl_surface.preferred_buffer_scale
constexpr uint32_t kSeatVersion = 9;       // wl_pointer.axis_value120 (v8)
constexpr uint32_t kOutputVersion = 4;     // wl_output.name
constexpr uint32_t kWmBaseVersion = 6;     // xdg_toplevel suspended state

// ---------------------------------------------------------------------
// Listener tables. They only forward to the Wayland/WindowWayland
// member functions.

const wl_registry_listener g_registryListener = {
  [](void* data, wl_registry* registry, uint32_t name, const char* iface, uint32_t version) {
    static_cast<Wayland*>(data)->onGlobal(registry, name, iface, version);
  },
  [](void* data, wl_registry*, uint32_t name) {
    static_cast<Wayland*>(data)->onGlobalRemove(name);
  },
};

const xdg_wm_base_listener g_wmBaseListener = {
  [](void*, xdg_wm_base* wmBase, uint32_t serial) { xdg_wm_base_pong(wmBase, serial); },
};

const wl_output_listener g_outputListener = {
  // geometry
  [](void*,
     wl_output*,
     int32_t,
     int32_t,
     int32_t,
     int32_t,
     int32_t,
     const char*,
     const char*,
     int32_t) {},
  // mode
  [](void* data, wl_output*, uint32_t flags, int32_t width, int32_t height, int32_t) {
    if (flags & WL_OUTPUT_MODE_CURRENT) {
      auto* out = static_cast<OutputWayland*>(data);
      out->width = width;
      out->height = height;
    }
  },
  // done
  [](void*, wl_output*) {},
  // scale
  [](void* data, wl_output*, int32_t factor) {
    static_cast<OutputWayland*>(data)->scale = std::max(1, factor);
  },
  // name
  [](void* data, wl_output*, const char* name) {
    static_cast<OutputWayland*>(data)->name = (name ? name : "");
  },
  // description
  [](void*, wl_output*, const char*) {},
};

const zxdg_output_v1_listener g_xdgOutputListener = {
  // logical_position
  [](void*, zxdg_output_v1*, int32_t, int32_t) {},
  // logical_size
  [](void* data, zxdg_output_v1*, int32_t width, int32_t height) {
    auto* out = static_cast<OutputWayland*>(data);
    out->logicalWidth = width;
    out->logicalHeight = height;
  },
  // done (deprecated since v3)
  [](void*, zxdg_output_v1*) {},
  // name (v2)
  [](void*, zxdg_output_v1*, const char*) {},
  // description (v2)
  [](void*, zxdg_output_v1*, const char*) {},
};

// Reads the main_device of a dmabuf feedback (we don't use the format
// tables, we only want to know which GPU the compositor prefers).
struct FeedbackState {
  dev_t pending = 0;
  std::function<void(dev_t)> done;
};

const zwp_linux_dmabuf_feedback_v1_listener g_feedbackListener = {
  // done
  [](void* data, zwp_linux_dmabuf_feedback_v1*) {
    auto* st = static_cast<FeedbackState*>(data);
    if (st->done && st->pending)
      st->done(st->pending);
  },
  // format_table
  [](void*, zwp_linux_dmabuf_feedback_v1*, int32_t fd, uint32_t) { close(fd); },
  // main_device
  [](void* data, zwp_linux_dmabuf_feedback_v1*, wl_array* device) {
    auto* st = static_cast<FeedbackState*>(data);
    if (device && device->size == sizeof(dev_t))
      std::memcpy(&st->pending, device->data, sizeof(dev_t));
  },
  // tranche_done
  [](void*, zwp_linux_dmabuf_feedback_v1*) {},
  // tranche_target_device
  [](void*, zwp_linux_dmabuf_feedback_v1*, wl_array*) {},
  // tranche_formats
  [](void*, zwp_linux_dmabuf_feedback_v1*, wl_array*) {},
  // tranche_flags
  [](void*, zwp_linux_dmabuf_feedback_v1*, uint32_t) {},
};

FeedbackState g_defaultFeedbackState;

const xdg_activation_token_v1_listener g_activationTokenListener = {
  // done
  [](void* data, xdg_activation_token_v1*, const char* token) {
    if (Wayland* wl = Wayland::instance())
      wl->onActivationToken(data, token);
  },
};

const zwp_pointer_gesture_pinch_v1_listener g_pinchListener = {
  // begin
  [](void* data,
     zwp_pointer_gesture_pinch_v1*,
     uint32_t serial,
     uint32_t,
     wl_surface* surface,
     uint32_t) { static_cast<Wayland*>(data)->onPinchBegin(serial, surface); },
  // update
  [](void* data,
     zwp_pointer_gesture_pinch_v1*,
     uint32_t,
     wl_fixed_t,
     wl_fixed_t,
     wl_fixed_t scale,
     wl_fixed_t) { static_cast<Wayland*>(data)->onPinchUpdate(scale); },
  // end
  [](void*, zwp_pointer_gesture_pinch_v1*, uint32_t, uint32_t, int32_t) {},
};

wl_touch_listener make_touch_listener()
{
  // Filled field by field (newer wl_seat versions add events)
  wl_touch_listener l = {};
  l.down = [](void* data,
              wl_touch*,
              uint32_t serial,
              uint32_t,
              wl_surface* surface,
              int32_t id,
              wl_fixed_t x,
              wl_fixed_t y) {
    static_cast<Wayland*>(data)->onTouchDown(serial, surface, id, x, y);
  };
  l.up = [](void* data, wl_touch*, uint32_t serial, uint32_t, int32_t id) {
    static_cast<Wayland*>(data)->onTouchUp(serial, id);
  };
  l.motion = [](void* data, wl_touch*, uint32_t, int32_t id, wl_fixed_t x, wl_fixed_t y) {
    static_cast<Wayland*>(data)->onTouchMotion(id, x, y);
  };
  l.frame = [](void*, wl_touch*) {};
  l.cancel = [](void* data, wl_touch*) { static_cast<Wayland*>(data)->onTouchCancel(); };
  l.shape = [](void*, wl_touch*, int32_t, wl_fixed_t, wl_fixed_t) {};
  l.orientation = [](void*, wl_touch*, int32_t, wl_fixed_t) {};
  return l;
}
const wl_touch_listener g_touchListener = make_touch_listener();

const wl_seat_listener g_seatListener = {
  [](void* data, wl_seat*, uint32_t caps) {
    static_cast<Wayland*>(data)->onSeatCapabilities(caps);
  },
  [](void*, wl_seat*, const char*) {},
};

const wl_pointer_listener g_pointerListener = {
  // enter
  [](void* data, wl_pointer*, uint32_t serial, wl_surface* surface, wl_fixed_t x, wl_fixed_t y) {
    static_cast<Wayland*>(data)->onPointerEnter(serial, surface, x, y);
  },
  // leave
  [](void* data, wl_pointer*, uint32_t serial, wl_surface* surface) {
    static_cast<Wayland*>(data)->onPointerLeave(serial, surface);
  },
  // motion
  [](void* data, wl_pointer*, uint32_t, wl_fixed_t x, wl_fixed_t y) {
    static_cast<Wayland*>(data)->onPointerMotion(x, y);
  },
  // button
  [](void* data, wl_pointer*, uint32_t serial, uint32_t, uint32_t button, uint32_t state) {
    static_cast<Wayland*>(data)->onPointerButton(serial, button, state);
  },
  // axis
  [](void* data, wl_pointer*, uint32_t, uint32_t axis, wl_fixed_t value) {
    static_cast<Wayland*>(data)->onPointerAxis(axis, value);
  },
  // frame (v5)
  [](void* data, wl_pointer*) { static_cast<Wayland*>(data)->onPointerFrame(); },
  // axis_source (v5)
  [](void* data, wl_pointer*, uint32_t source) {
    static_cast<Wayland*>(data)->onPointerAxisSource(source);
  },
  // axis_stop (v5)
  [](void*, wl_pointer*, uint32_t, uint32_t) {},
  // axis_discrete (v5, deprecated in v8)
  [](void* data, wl_pointer*, uint32_t axis, int32_t discrete) {
    static_cast<Wayland*>(data)->onPointerAxisDiscrete(axis, discrete);
  },
  // axis_value120 (v8)
  [](void* data, wl_pointer*, uint32_t axis, int32_t value120) {
    static_cast<Wayland*>(data)->onPointerAxisValue120(axis, value120);
  },
  // axis_relative_direction (v9)
  [](void*, wl_pointer*, uint32_t, uint32_t) {},
};

const wl_keyboard_listener g_keyboardListener = {
  // keymap
  [](void* data, wl_keyboard*, uint32_t format, int32_t fd, uint32_t size) {
    static_cast<Wayland*>(data)->onKeyboardKeymap(format, fd, size);
  },
  // enter
  [](void* data, wl_keyboard*, uint32_t serial, wl_surface* surface, wl_array* keys) {
    std::vector<uint32_t> pressed;
    if (keys) {
      const auto* begin = static_cast<const uint32_t*>(keys->data);
      pressed.assign(begin, begin + keys->size / sizeof(uint32_t));
    }
    static_cast<Wayland*>(data)->onKeyboardEnter(serial, surface, pressed);
  },
  // leave
  [](void* data, wl_keyboard*, uint32_t serial, wl_surface* surface) {
    static_cast<Wayland*>(data)->onKeyboardLeave(serial, surface);
  },
  // key
  [](void* data, wl_keyboard*, uint32_t serial, uint32_t, uint32_t key, uint32_t state) {
    static_cast<Wayland*>(data)->onKeyboardKey(serial, key, state);
  },
  // modifiers
  [](void* data,
     wl_keyboard*,
     uint32_t,
     uint32_t depressed,
     uint32_t latched,
     uint32_t locked,
     uint32_t group) {
    static_cast<Wayland*>(data)->onKeyboardModifiers(depressed, latched, locked, group);
  },
  // repeat_info (v4)
  [](void* data, wl_keyboard*, int32_t rate, int32_t delay) {
    static_cast<Wayland*>(data)->onKeyboardRepeatInfo(rate, delay);
  },
};

Event::MouseButton get_mouse_button_from_linux(const uint32_t button)
{
  switch (button) {
    case BTN_LEFT:    return Event::LeftButton;
    case BTN_RIGHT:   return Event::RightButton;
    case BTN_MIDDLE:  return Event::MiddleButton;
    case BTN_SIDE:
    case BTN_BACK:    return Event::X1Button;
    case BTN_EXTRA:
    case BTN_FORWARD: return Event::X2Button;
  }
  return Event::NoneButton;
}

wp_cursor_shape_device_v1_shape get_cursor_shape(const NativeCursor cursor)
{
  switch (cursor) {
    case NativeCursor::Arrow:     return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    case NativeCursor::Crosshair: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_CROSSHAIR;
    case NativeCursor::IBeam:     return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_TEXT;
    case NativeCursor::Wait:      return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_WAIT;
    case NativeCursor::Link:      return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER;
    case NativeCursor::Help:      return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_HELP;
    case NativeCursor::Forbidden: return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NOT_ALLOWED;
    case NativeCursor::Move:      return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_MOVE;
    case NativeCursor::SizeN:     return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE;
    case NativeCursor::SizeNS:    return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
    case NativeCursor::SizeS:     return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE;
    case NativeCursor::SizeW:     return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE;
    case NativeCursor::SizeE:     return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE;
    case NativeCursor::SizeWE:    return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
    case NativeCursor::SizeNW:    return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE;
    case NativeCursor::SizeNE:    return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE;
    case NativeCursor::SizeSW:    return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE;
    case NativeCursor::SizeSE:    return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE;
    default:                      return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
  }
}

const char* get_cursor_theme_name(const NativeCursor cursor)
{
  switch (cursor) {
    case NativeCursor::Arrow:     return "default";
    case NativeCursor::Crosshair: return "crosshair";
    case NativeCursor::IBeam:     return "text";
    case NativeCursor::Wait:      return "wait";
    case NativeCursor::Link:      return "pointer";
    case NativeCursor::Help:      return "help";
    case NativeCursor::Forbidden: return "not-allowed";
    case NativeCursor::Move:      return "move";
    case NativeCursor::SizeN:     return "n-resize";
    case NativeCursor::SizeNS:    return "ns-resize";
    case NativeCursor::SizeS:     return "s-resize";
    case NativeCursor::SizeW:     return "w-resize";
    case NativeCursor::SizeE:     return "e-resize";
    case NativeCursor::SizeWE:    return "ew-resize";
    case NativeCursor::SizeNW:    return "nw-resize";
    case NativeCursor::SizeNE:    return "ne-resize";
    case NativeCursor::SizeSW:    return "sw-resize";
    case NativeCursor::SizeSE:    return "se-resize";
    default:                      return "default";
  }
}

// Spacing character shown for a dead key while composing (e.g. the
// acute accent while waiting for the vowel).
int get_dead_key_char(const xkb_keysym_t sym)
{
  switch (sym) {
    case XKB_KEY_dead_grave:       return 0x60;  // `
    case XKB_KEY_dead_acute:       return 0xB4;  // ´
    case XKB_KEY_dead_circumflex:  return 0x5E;  // ^
    case XKB_KEY_dead_tilde:       return 0x7E;  // ~
    case XKB_KEY_dead_macron:      return 0xAF;  // ¯
    case XKB_KEY_dead_breve:       return 0x2D8; // ˘
    case XKB_KEY_dead_abovedot:    return 0x2D9; // ˙
    case XKB_KEY_dead_diaeresis:   return 0xA8;  // ¨
    case XKB_KEY_dead_abovering:   return 0x2DA; // ˚
    case XKB_KEY_dead_doubleacute: return 0x2DD; // ˝
    case XKB_KEY_dead_caron:       return 0x2C7; // ˇ
    case XKB_KEY_dead_cedilla:     return 0xB8;  // ¸
    case XKB_KEY_dead_ogonek:      return 0x2DB; // ˛
  }
  return 0;
}

std::string get_locale()
{
  for (const char* var : { "LC_ALL", "LC_CTYPE", "LANG" }) {
    const char* value = getenv(var);
    if (value && *value)
      return value;
  }
  return "C";
}

} // anonymous namespace

double OutputWayland::scaleFactor() const
{
  // The mode size is in device pixels and the xdg-output size in
  // logical units (both can be rotated, so compare the longest sides).
  const int device = std::max(width, height);
  const int logical = std::max(logicalWidth, logicalHeight);
  if (device > 0 && logical > 0)
    return double(device) / double(logical);
  return double(std::max(1, scale));
}

// static
Wayland* Wayland::instance()
{
  return g_instance;
}

// static
Wayland* Wayland::connect()
{
  if (g_instance)
    return g_instance;
  if (g_connectFailed)
    return nullptr;

  auto wl = std::unique_ptr<Wayland>(new Wayland);
  if (!wl->init()) {
    g_connectFailed = true;
    return nullptr;
  }
  g_instance = wl.release();
  return g_instance;
}

// static
void Wayland::disconnect()
{
  delete g_instance;
  g_instance = nullptr;
}

Wayland::Wayland()
{
}

Wayland::~Wayland()
{
  ASSERT(m_windows.empty());

  stopRepeat();
  if (m_repeatFd >= 0)
    close(m_repeatFd);

#if CLIP_EXTERNAL
  if (clip::external::get_transport() == m_dataDevice.get())
    clip::external::set_transport(nullptr);
#endif
  m_dataDevice.reset();
  if (m_dataDeviceManager)
    wl_data_device_manager_destroy(m_dataDeviceManager);
  m_textInputIME.reset();
  if (m_textInputManager)
    zwp_text_input_manager_v3_destroy(m_textInputManager);
  m_tablet.reset();
  if (m_tabletManager)
    zwp_tablet_manager_v2_destroy(m_tabletManager);

  releasePointer();
  releaseKeyboard();

  if (m_cursorViewport)
    wp_viewport_destroy(m_cursorViewport);
  if (m_cursorSurface)
    wl_surface_destroy(m_cursorSurface);
  if (m_cursorTheme)
    wl_cursor_theme_destroy(m_cursorTheme);
  if (m_cursorShapeManager)
    wp_cursor_shape_manager_v1_destroy(m_cursorShapeManager);
  if (m_fractionalScaleManager)
    wp_fractional_scale_manager_v1_destroy(m_fractionalScaleManager);
  if (m_viewporter)
    wp_viewporter_destroy(m_viewporter);
  if (m_dialogManager)
    xdg_wm_dialog_v1_destroy(m_dialogManager);
  for (auto& req : m_activationRequests)
    xdg_activation_token_v1_destroy(static_cast<xdg_activation_token_v1*>(req->token));
  m_activationRequests.clear();
  if (m_activation)
    xdg_activation_v1_destroy(m_activation);
  if (m_iconManager)
    xdg_toplevel_icon_manager_v1_destroy(m_iconManager);
  if (m_gestures)
    zwp_pointer_gestures_v1_destroy(m_gestures);
  if (m_defaultFeedback)
    zwp_linux_dmabuf_feedback_v1_destroy(m_defaultFeedback);
  if (m_dmabuf)
    zwp_linux_dmabuf_v1_destroy(m_dmabuf);
  if (m_xdgOutputManager)
    zxdg_output_manager_v1_destroy(m_xdgOutputManager);
  if (m_decorationManager)
    zxdg_decoration_manager_v1_destroy(m_decorationManager);
  for (auto& out : m_outputs) {
    if (out->xdgOutput)
      zxdg_output_v1_destroy(out->xdgOutput);
    if (wl_output_get_version(out->output) >= WL_OUTPUT_RELEASE_SINCE_VERSION)
      wl_output_release(out->output);
    else
      wl_output_destroy(out->output);
  }
  m_outputs.clear();
  if (m_seat)
    wl_seat_destroy(m_seat);
  if (m_wmBase)
    xdg_wm_base_destroy(m_wmBase);
  if (m_shm)
    wl_shm_destroy(m_shm);
  if (m_compositor)
    wl_compositor_destroy(m_compositor);
  if (m_registry)
    wl_registry_destroy(m_registry);

  if (m_composeState)
    xkb_compose_state_unref(m_composeState);
  if (m_composeTable)
    xkb_compose_table_unref(m_composeTable);
  if (m_xkbState)
    xkb_state_unref(m_xkbState);
  if (m_xkbKeymap)
    xkb_keymap_unref(m_xkbKeymap);
  if (m_xkbContext)
    xkb_context_unref(m_xkbContext);

#if LAF_WAYLAND_VULKAN
  VulkanDevice::destroyAll();
#endif

  if (m_display) {
    wl_display_flush(m_display);
    wl_display_disconnect(m_display);
  }
}

bool Wayland::init()
{
  m_display = wl_display_connect(nullptr);
  if (!m_display) {
    LOG(ERROR,
        "WL: Cannot connect to the Wayland compositor (WAYLAND_DISPLAY=%s)\n",
        getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "");
    return false;
  }

  m_xkbContext = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  if (m_xkbContext) {
    // Compose sequences (dead keys and the Compose key) from the
    // user's locale (and ~/.XCompose).
    m_composeTable = xkb_compose_table_new_from_locale(m_xkbContext,
                                                       get_locale().c_str(),
                                                       XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (m_composeTable)
      m_composeState = xkb_compose_state_new(m_composeTable, XKB_COMPOSE_STATE_NO_FLAGS);
  }
  m_repeatFd = timerfd_create(CLOCK_MONOTONIC, TFD_CLOEXEC | TFD_NONBLOCK);

  m_registry = wl_display_get_registry(m_display);
  wl_registry_add_listener(m_registry, &g_registryListener, this);

  // First roundtrip to get the globals, second one to receive the
  // initial events of the bound objects (outputs, seat).
  wl_display_roundtrip(m_display);
  wl_display_roundtrip(m_display);

  if (!m_compositor || !m_shm || !m_wmBase) {
    LOG(ERROR, "WL: The compositor doesn't support wl_compositor, wl_shm, or xdg_wm_base\n");
    return false;
  }

  m_cursorSurface = wl_compositor_create_surface(m_compositor);
  if (m_viewporter)
    m_cursorViewport = wp_viewporter_get_viewport(m_viewporter, m_cursorSurface);

  // Input methods
  if (m_textInputManager && m_seat)
    m_textInputIME = std::make_unique<TextInputWayland>(this, m_textInputManager, m_seat);

  // Pen tablets
  if (m_tabletManager && m_seat)
    m_tablet = std::make_unique<TabletWayland>(this, m_tabletManager, m_seat);

  // Clipboard and drag & drop
  if (m_dataDeviceManager && m_seat) {
    m_dataDevice = std::make_unique<DataDeviceWayland>(this, m_dataDeviceManager, m_seat);
#if CLIP_EXTERNAL
    clip::external::set_transport(m_dataDevice.get());
#endif
  }

  for (const auto& out : m_outputs) {
    LOG(VERBOSE,
        "WL: Output %s %dx%d scale=%d factor=%.3f\n",
        out->name.c_str(),
        out->width,
        out->height,
        out->scale,
        out->scaleFactor());
  }
  LOG(VERBOSE,
      "WL: fractional-scale=%s viewporter=%s cursor-shape=%s xdg-decoration=%s\n",
      m_fractionalScaleManager ? "yes" : "no",
      m_viewporter ? "yes" : "no",
      m_cursorShapeManager ? "yes" : "no",
      m_decorationManager ? "yes" : "no");
  return true;
}

int Wayland::fd() const
{
  return wl_display_get_fd(m_display);
}

void Wayland::onGlobal(wl_registry* registry,
                       const uint32_t name,
                       const char* iface,
                       const uint32_t version)
{
  auto bind = [&](const wl_interface* interface, uint32_t ourVersion) {
    return wl_registry_bind(registry, name, interface, std::min(version, ourVersion));
  };

  if (std::strcmp(iface, wl_compositor_interface.name) == 0) {
    m_compositor = static_cast<wl_compositor*>(bind(&wl_compositor_interface, kCompositorVersion));
  }
  else if (std::strcmp(iface, zwp_text_input_manager_v3_interface.name) == 0) {
    m_textInputManager = static_cast<zwp_text_input_manager_v3*>(
      bind(&zwp_text_input_manager_v3_interface, 1));
  }
  else if (std::strcmp(iface, zwp_tablet_manager_v2_interface.name) == 0) {
    // Version 1 is enough (v2 adds pad dials and the tablet bus type).
    m_tabletManager = static_cast<zwp_tablet_manager_v2*>(
      bind(&zwp_tablet_manager_v2_interface, 1));
  }
  else if (std::strcmp(iface, wl_data_device_manager_interface.name) == 0) {
    m_dataDeviceManager = static_cast<wl_data_device_manager*>(
      bind(&wl_data_device_manager_interface, 3));
  }
  else if (std::strcmp(iface, wl_shm_interface.name) == 0) {
    m_shm = static_cast<wl_shm*>(bind(&wl_shm_interface, 1));
  }
  else if (std::strcmp(iface, xdg_wm_base_interface.name) == 0) {
    m_wmBase = static_cast<xdg_wm_base*>(bind(&xdg_wm_base_interface, kWmBaseVersion));
    xdg_wm_base_add_listener(m_wmBase, &g_wmBaseListener, this);
  }
  else if (std::strcmp(iface, wl_seat_interface.name) == 0) {
    // We support only one seat (the first one).
    if (!m_seat) {
      m_seatVersion = std::min(version, kSeatVersion);
      m_seat = static_cast<wl_seat*>(bind(&wl_seat_interface, kSeatVersion));
      wl_seat_add_listener(m_seat, &g_seatListener, this);
    }
  }
  else if (std::strcmp(iface, wl_output_interface.name) == 0) {
    auto out = std::make_unique<OutputWayland>();
    out->globalName = name;
    out->output = static_cast<wl_output*>(bind(&wl_output_interface, kOutputVersion));
    wl_output_add_listener(out->output, &g_outputListener, out.get());
    createXdgOutput(out.get());
    m_outputs.push_back(std::move(out));
  }
  else if (std::strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
    m_decorationManager = static_cast<zxdg_decoration_manager_v1*>(
      bind(&zxdg_decoration_manager_v1_interface, 1));
  }
  else if (std::strcmp(iface, zxdg_output_manager_v1_interface.name) == 0) {
    m_xdgOutputManager = static_cast<zxdg_output_manager_v1*>(
      bind(&zxdg_output_manager_v1_interface, 3));
    for (auto& out : m_outputs)
      createXdgOutput(out.get());
  }
  else if (std::strcmp(iface, zwp_linux_dmabuf_v1_interface.name) == 0) {
    // Version 4 has the feedback objects; version 6 replaces
    // main_device (we don't need more than version 5).
    if (version >= 4) {
      m_dmabuf = static_cast<zwp_linux_dmabuf_v1*>(bind(&zwp_linux_dmabuf_v1_interface, 5));
      g_defaultFeedbackState.done = [this](dev_t dev) { onDefaultMainDevice(dev); };
      m_defaultFeedback = zwp_linux_dmabuf_v1_get_default_feedback(m_dmabuf);
      zwp_linux_dmabuf_feedback_v1_add_listener(m_defaultFeedback,
                                                &g_feedbackListener,
                                                &g_defaultFeedbackState);
    }
  }
  else if (std::strcmp(iface, xdg_toplevel_icon_manager_v1_interface.name) == 0) {
    m_iconManager = static_cast<xdg_toplevel_icon_manager_v1*>(
      bind(&xdg_toplevel_icon_manager_v1_interface, 1));
  }
  else if (std::strcmp(iface, xdg_activation_v1_interface.name) == 0) {
    m_activation = static_cast<xdg_activation_v1*>(bind(&xdg_activation_v1_interface, 1));
  }
  else if (std::strcmp(iface, zwp_pointer_gestures_v1_interface.name) == 0) {
    m_gestures = static_cast<zwp_pointer_gestures_v1*>(bind(&zwp_pointer_gestures_v1_interface, 1));
  }
  else if (std::strcmp(iface, xdg_wm_dialog_v1_interface.name) == 0) {
    m_dialogManager = static_cast<xdg_wm_dialog_v1*>(bind(&xdg_wm_dialog_v1_interface, 1));
  }
  else if (std::strcmp(iface, wp_viewporter_interface.name) == 0) {
    m_viewporter = static_cast<wp_viewporter*>(bind(&wp_viewporter_interface, 1));
  }
  else if (std::strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
    m_fractionalScaleManager = static_cast<wp_fractional_scale_manager_v1*>(
      bind(&wp_fractional_scale_manager_v1_interface, 1));
  }
  else if (std::strcmp(iface, wp_cursor_shape_manager_v1_interface.name) == 0) {
    m_cursorShapeManager = static_cast<wp_cursor_shape_manager_v1*>(
      bind(&wp_cursor_shape_manager_v1_interface, 1));
  }
}

void Wayland::createXdgOutput(OutputWayland* out)
{
  if (!m_xdgOutputManager || out->xdgOutput)
    return;
  out->xdgOutput = zxdg_output_manager_v1_get_xdg_output(m_xdgOutputManager, out->output);
  zxdg_output_v1_add_listener(out->xdgOutput, &g_xdgOutputListener, out);
}

void Wayland::onGlobalRemove(const uint32_t name)
{
  auto it = std::find_if(m_outputs.begin(), m_outputs.end(), [name](const auto& out) {
    return out->globalName == name;
  });
  if (it != m_outputs.end()) {
    if ((*it)->xdgOutput)
      zxdg_output_v1_destroy((*it)->xdgOutput);
    wl_output_destroy((*it)->output);
    m_outputs.erase(it);
  }
}

OutputWayland* Wayland::outputFromWlOutput(wl_output* output) const
{
  for (const auto& out : m_outputs) {
    if (out->output == output)
      return out.get();
  }
  return nullptr;
}

void Wayland::addWindow(WindowWayland* window)
{
  m_windows.insert(window);
  // The first top-level window decides where all our windows render
  if (!m_mainWindow && window->isMainWindowCandidate())
    m_mainWindow = window;
}

std::vector<gfx::Point> Wayland::virtualOrigins() const
{
  std::vector<gfx::Point> origins;
  for (const WindowWayland* window : m_windows) {
    const gfx::Point origin = window->rootToplevelOrigin();
    if (origin != gfx::Point(0, 0) &&
        std::find(origins.begin(), origins.end(), origin) == origins.end())
      origins.push_back(origin);
  }
  return origins;
}

dev_t Wayland::preferredGpu() const
{
  return (m_mainWindowDevice ? m_mainWindowDevice : m_defaultMainDevice);
}

void Wayland::onDefaultMainDevice(const dev_t device)
{
  m_defaultMainDevice = device;
  if (!m_mainWindowDevice && device != m_currentGpu)
    m_gpuChanged = true;
}

void Wayland::onWindowMainDevice(WindowWayland* window, const dev_t device)
{
  if (window != m_mainWindow || device == m_mainWindowDevice)
    return;
  m_mainWindowDevice = device;
  if (device != m_currentGpu)
    m_gpuChanged = true;
}

void Wayland::removeWindow(WindowWayland* window)
{
  if (m_mainWindow == window)
    m_mainWindow = nullptr;
  forgetWindowFocus(window);
  m_windows.erase(window);
}

WindowWayland* Wayland::windowFromSurface(wl_surface* surface) const
{
  if (!surface)
    return nullptr;
  for (WindowWayland* window : m_windows) {
    if (window->wlSurface() == surface)
      return window;
  }
  return nullptr;
}

void Wayland::forgetWindowFocus(WindowWayland* window)
{
  if (m_pinchWindow == window)
    m_pinchWindow = nullptr;
  if (m_touchWindow == window) {
    m_touchWindow = nullptr;
    m_touchId = -1;
  }
  for (auto& req : m_activationRequests) {
    if (req->window == window)
      req->window = nullptr;
  }
  if (m_pendingActivation == window)
    m_pendingActivation = nullptr;
  if (m_textInputIME)
    m_textInputIME->forgetWindow(window);
  if (m_tablet)
    m_tablet->forgetWindow(window);
  if (m_lastPointerWindow == window)
    m_lastPointerWindow = nullptr;
  if (m_pointerFocus == window)
    m_pointerFocus = nullptr;
  if (m_keyboardFocus == window) {
    m_keyboardFocus = nullptr;
    stopRepeat();
  }
}

// ---------------------------------------------------------------------
// Seat

void Wayland::onSeatCapabilities(const uint32_t caps)
{
  const bool hasPointer = (caps & WL_SEAT_CAPABILITY_POINTER);
  const bool hasKeyboard = (caps & WL_SEAT_CAPABILITY_KEYBOARD);

  if (hasPointer && !m_pointer) {
    m_pointer = wl_seat_get_pointer(m_seat);
    wl_pointer_add_listener(m_pointer, &g_pointerListener, this);
    if (m_cursorShapeManager) {
      m_cursorShapeDevice = wp_cursor_shape_manager_v1_get_pointer(m_cursorShapeManager, m_pointer);
    }
    if (m_gestures) {
      m_pinch = zwp_pointer_gestures_v1_get_pinch_gesture(m_gestures, m_pointer);
      zwp_pointer_gesture_pinch_v1_add_listener(m_pinch, &g_pinchListener, this);
    }
  }
  else if (!hasPointer && m_pointer) {
    releasePointer();
  }

  const bool hasTouch = (caps & WL_SEAT_CAPABILITY_TOUCH);
  if (hasTouch && !m_touch) {
    m_touch = wl_seat_get_touch(m_seat);
    wl_touch_add_listener(m_touch, &g_touchListener, this);
  }
  else if (!hasTouch && m_touch) {
    if (m_seatVersion >= WL_TOUCH_RELEASE_SINCE_VERSION)
      wl_touch_release(m_touch);
    else
      wl_touch_destroy(m_touch);
    m_touch = nullptr;
    m_touchId = -1;
    m_touchWindow = nullptr;
  }

  if (hasKeyboard && !m_keyboard) {
    m_keyboard = wl_seat_get_keyboard(m_seat);
    wl_keyboard_add_listener(m_keyboard, &g_keyboardListener, this);
  }
  else if (!hasKeyboard && m_keyboard) {
    releaseKeyboard();
  }
}

void Wayland::releasePointer()
{
  if (m_pinch) {
    zwp_pointer_gesture_pinch_v1_destroy(m_pinch);
    m_pinch = nullptr;
  }
  if (m_cursorShapeDevice) {
    wp_cursor_shape_device_v1_destroy(m_cursorShapeDevice);
    m_cursorShapeDevice = nullptr;
  }
  if (m_pointer) {
    if (m_seatVersion >= WL_POINTER_RELEASE_SINCE_VERSION)
      wl_pointer_release(m_pointer);
    else
      wl_pointer_destroy(m_pointer);
    m_pointer = nullptr;
  }
  m_pointerFocus = nullptr;
}

void Wayland::releaseKeyboard()
{
  stopRepeat();
  if (m_keyboard) {
    if (m_seatVersion >= WL_KEYBOARD_RELEASE_SINCE_VERSION)
      wl_keyboard_release(m_keyboard);
    else
      wl_keyboard_destroy(m_keyboard);
    m_keyboard = nullptr;
  }
  m_keyboardFocus = nullptr;
  m_pressedScancodes.clear();
}

// ---------------------------------------------------------------------
// Pointer

void Wayland::onPointerEnter(const uint32_t serial,
                             wl_surface* surface,
                             const int32_t x,
                             const int32_t y)
{
  m_pointerEnterSerial = serial;
  m_pointerFocus = windowFromSurface(surface);
  m_pointerX = x;
  m_pointerY = y;
  if (!m_pointerFocus)
    return;
  m_lastPointerWindow = m_pointerFocus;

  updateCursor(m_pointerFocus);

  Event ev;
  ev.setType(Event::MouseEnter);
  ev.setModifiers(keyModifiers());
  ev.setPosition(m_pointerFocus->surfaceToLaf(x, y));
  ev.setPointerType(PointerType::Mouse);
  m_pointerFocus->queueMouseEvent(ev);

  // The compositor doesn't send a motion event when the pointer
  // enters at the position where it already was (e.g. a dialog under
  // it closed). Apps update the widget under the mouse on MouseMove
  // only, so without this the next click would go to the widget that
  // was under the mouse before (even in another window).
  ev.setType(Event::MouseMove);
  m_pointerFocus->queueMouseEvent(ev);
}

void Wayland::onPointerLeave(const uint32_t serial, wl_surface* surface)
{
  WindowWayland* window = windowFromSurface(surface);
  if (window) {
    Event ev;
    ev.setType(Event::MouseLeave);
    ev.setModifiers(keyModifiers());
    ev.setPosition(window->surfaceToLaf(m_pointerX, m_pointerY));
    ev.setPointerType(PointerType::Mouse);
    window->queueMouseEvent(ev);
  }
  if (m_pointerFocus == window)
    m_pointerFocus = nullptr;
}

void Wayland::onPointerMotion(const int32_t x, const int32_t y)
{
  m_pointerX = x;
  m_pointerY = y;
  if (!m_pointerFocus)
    return;

  Event ev;
  ev.setType(Event::MouseMove);
  ev.setModifiers(keyModifiers());
  ev.setPosition(m_pointerFocus->surfaceToLaf(x, y));
  ev.setPointerType(PointerType::Mouse);
  m_pointerFocus->queueMouseEvent(ev);
}

void Wayland::onPointerButton(const uint32_t serial, const uint32_t button, const uint32_t state)
{
  if (state == WL_POINTER_BUTTON_STATE_PRESSED)
    m_lastInputSerial = serial;

  if (!m_pointerFocus)
    return;

  const Event::MouseButton mb = get_mouse_button_from_linux(button);
  if (mb == Event::NoneButton)
    return;

  Event ev;
  ev.setType(state == WL_POINTER_BUTTON_STATE_PRESSED ? Event::MouseDown : Event::MouseUp);
  ev.setButton(mb);
  ev.setModifiers(keyModifiers());
  ev.setPosition(m_pointerFocus->surfaceToLaf(m_pointerX, m_pointerY));
  ev.setPointerType(PointerType::Mouse);
  m_pointerFocus->queueMouseEvent(ev);
}

void Wayland::onPointerAxis(const uint32_t axis, const int32_t value)
{
  if (axis > 1)
    return;
  m_axis.hasContinuous = true;
  m_axis.value[axis] += wl_fixed_to_double(value);

  // Before wl_pointer v5 there is no frame event.
  if (m_seatVersion < WL_POINTER_FRAME_SINCE_VERSION)
    onPointerFrame();
}

void Wayland::onPointerAxisSource(const uint32_t source)
{
  m_axis.source = source;
}

void Wayland::onPointerAxisValue120(const uint32_t axis, const int32_t value120)
{
  if (axis > 1)
    return;
  m_axis.hasValue120 = true;
  m_axis.value120[axis] += value120;
}

void Wayland::onPointerAxisDiscrete(const uint32_t axis, const int32_t discrete)
{
  if (axis > 1)
    return;
  m_axis.hasDiscrete = true;
  m_axis.value120[axis] += discrete * 120;
}

void Wayland::onPointerFrame()
{
  auto axis = m_axis;
  m_axis = {};

  if (!m_pointerFocus || !(axis.hasValue120 || axis.hasDiscrete || axis.hasContinuous))
    return;

  // Mouse wheels give "clicks" (value120/discrete), touchpads give
  // continuous values in surface units.
  const bool wheel = (axis.hasValue120 || axis.hasDiscrete ||
                      axis.source == WL_POINTER_AXIS_SOURCE_WHEEL);
  gfx::Point delta;

  if (wheel) {
    for (int i = 0; i < 2; ++i) {
      int v = axis.value120[i] + m_value120Remainder[i];
      // Without value120 (an old compositor), use the continuous
      // value sign as one click.
      if (!axis.hasValue120 && !axis.hasDiscrete && axis.value[i] != 0.0)
        v = (axis.value[i] > 0.0 ? 120 : -120);
      const int clicks = v / 120;
      m_value120Remainder[i] = v - clicks * 120;
      (i == 0 ? delta.y : delta.x) = clicks;
    }
    if (delta == gfx::Point(0, 0))
      return;
  }
  else {
    for (int i = 0; i < 2; ++i) {
      const double v = axis.value[i] * m_pointerFocus->scaleFactor() / m_pointerFocus->scale() +
                       m_preciseRemainder[i];
      const int px = int(std::trunc(v));
      m_preciseRemainder[i] = v - px;
      (i == 0 ? delta.y : delta.x) = px;
    }
    if (delta == gfx::Point(0, 0))
      return;
  }

  Event ev;
  ev.setType(Event::MouseWheel);
  ev.setModifiers(keyModifiers());
  ev.setPosition(m_pointerFocus->surfaceToLaf(m_pointerX, m_pointerY));
  ev.setWheelDelta(delta);
  ev.setPreciseWheel(!wheel);
  ev.setPointerType(wheel ? PointerType::Mouse : PointerType::Touchpad);
  m_pointerFocus->queueMouseEvent(ev);
}

void Wayland::activateWindow(WindowWayland* window)
{
  if (!m_activation || !window || !window->wlSurface())
    return;
  // Wait until all our windows are on screen: compositors usually
  // focus a window when it's mapped, and an app activates a window
  // just after creating another one (e.g. Aseprite activates the main
  // window after opening the floating Preview window).
  m_pendingActivation = window;
}

void Wayland::requestActivationToken(WindowWayland* window)
{
  auto req = std::make_unique<ActivationRequest>();
  req->window = window;
  auto* token = xdg_activation_v1_get_activation_token(m_activation);
  req->token = token;
  xdg_activation_token_v1_add_listener(token, &g_activationTokenListener, req.get());
  // The token is valid if it comes from a recent input event in one of
  // our windows (focus stealing prevention).
  if (m_seat && m_lastInputSerial)
    xdg_activation_token_v1_set_serial(token, m_lastInputSerial, m_seat);
  if (m_keyboardFocus)
    xdg_activation_token_v1_set_surface(token, m_keyboardFocus->wlSurface());
  xdg_activation_token_v1_commit(token);
  m_activationRequests.push_back(std::move(req));
  wl_display_flush(m_display);
}

void Wayland::onActivationToken(void* request, const char* token)
{
  auto it = std::find_if(m_activationRequests.begin(),
                         m_activationRequests.end(),
                         [request](const auto& r) { return r.get() == request; });
  if (it == m_activationRequests.end())
    return;
  if ((*it)->window && token)
    xdg_activation_v1_activate(m_activation, token, (*it)->window->wlSurface());
  xdg_activation_token_v1_destroy(static_cast<xdg_activation_token_v1*>((*it)->token));
  m_activationRequests.erase(it);
}

void Wayland::onPinchBegin(const uint32_t serial, wl_surface* surface)
{
  m_pinchWindow = windowFromSurface(surface);
  m_pinchScale = 1.0;
}

void Wayland::onPinchUpdate(const int32_t scale)
{
  if (!m_pinchWindow)
    return;

  // TouchMagnify events carry the change of magnification since the
  // previous event (as on macOS).
  const double s = wl_fixed_to_double(scale);
  const double delta = s - m_pinchScale;
  m_pinchScale = s;
  if (delta == 0.0)
    return;

  Event ev;
  ev.setType(Event::TouchMagnify);
  ev.setMagnification(float(delta));
  ev.setModifiers(keyModifiers());
  ev.setPosition(m_pinchWindow->surfaceToLaf(m_pointerX, m_pointerY));
  ev.setPointerType(PointerType::Touchpad);
  m_pinchWindow->queueEvent(ev);
}

void Wayland::onTouchDown(const uint32_t serial,
                          wl_surface* surface,
                          const int32_t id,
                          const int32_t x,
                          const int32_t y)
{
  m_lastInputSerial = serial;
  if (m_touchId >= 0) // Only the first touch point acts as the mouse
    return;
  m_touchWindow = windowFromSurface(surface);
  if (!m_touchWindow)
    return;
  m_touchId = id;
  setLastPointerPosition(m_touchWindow, x, y);

  Event ev;
  ev.setModifiers(keyModifiers());
  ev.setPosition(m_touchWindow->surfaceToLaf(x, y));
  ev.setPointerType(PointerType::Touch);
  ev.setType(Event::MouseMove);
  m_touchWindow->queueMouseEvent(ev);
  ev.setType(Event::MouseDown);
  ev.setButton(Event::LeftButton);
  m_touchWindow->queueMouseEvent(ev);
}

void Wayland::onTouchMotion(const int32_t id, const int32_t x, const int32_t y)
{
  if (id != m_touchId || !m_touchWindow)
    return;
  setLastPointerPosition(m_touchWindow, x, y);

  Event ev;
  ev.setType(Event::MouseMove);
  ev.setModifiers(keyModifiers());
  ev.setPosition(m_touchWindow->surfaceToLaf(x, y));
  ev.setPointerType(PointerType::Touch);
  m_touchWindow->queueMouseEvent(ev);
}

void Wayland::onTouchUp(const uint32_t serial, const int32_t id)
{
  if (id != m_touchId)
    return;
  if (m_touchWindow) {
    Event ev;
    ev.setType(Event::MouseUp);
    ev.setButton(Event::LeftButton);
    ev.setModifiers(keyModifiers());
    ev.setPosition(m_touchWindow->surfaceToLaf(m_pointerX, m_pointerY));
    ev.setPointerType(PointerType::Touch);
    m_touchWindow->queueMouseEvent(ev);
  }
  m_touchId = -1;
  m_touchWindow = nullptr;
}

void Wayland::onTouchCancel()
{
  if (m_touchId >= 0)
    onTouchUp(0, m_touchId);
}

gfx::Point Wayland::pointerPosition() const
{
  if (!m_lastPointerWindow)
    return gfx::Point(0, 0);
  return m_lastPointerWindow->surfaceToScreen(m_pointerX, m_pointerY);
}

// ---------------------------------------------------------------------
// Cursor

void Wayland::updateCursor(WindowWayland* window)
{
  if (!window)
    return;

  if (m_pointer && window == m_pointerFocus) {
    CursorTarget target;
    target.pointer = m_pointer;
    target.shapeDevice = m_cursorShapeDevice;
    target.surface = m_cursorSurface;
    target.viewport = m_cursorViewport;
    target.serial = m_pointerEnterSerial;
    applyCursor(window, target);
  }

  if (m_tablet)
    m_tablet->updateCursor(window);
}

void Wayland::applyCursor(WindowWayland* window, const CursorTarget& target)
{
  const int scale = window->cursorScale();

  if (window->hasCustomCursor()) {
    setCustomCursor(target, static_cast<CursorWayland*>(window->customCursor().get()), window);
    return;
  }

  const NativeCursor cursor = window->nativeCursorShape();
  if (cursor == NativeCursor::Hidden) {
    setTargetSurface(target, nullptr, 0, 0);
    return;
  }

  if (target.shapeDevice) {
    wp_cursor_shape_device_v1_set_shape(target.shapeDevice,
                                        target.serial,
                                        get_cursor_shape(cursor));
    return;
  }

  if (!setThemeCursor(target, cursor, scale) && cursor != NativeCursor::Arrow)
    setThemeCursor(target, NativeCursor::Arrow, scale);
}

void Wayland::setTargetSurface(const CursorTarget& target,
                               wl_surface* surface,
                               const int32_t hotspotX,
                               const int32_t hotspotY)
{
  if (target.pointer)
    wl_pointer_set_cursor(target.pointer, target.serial, surface, hotspotX, hotspotY);
  else if (target.tool)
    zwp_tablet_tool_v2_set_cursor(target.tool, target.serial, surface, hotspotX, hotspotY);
}

bool Wayland::setThemeCursor(const CursorTarget& target, const NativeCursor cursor, const int scale)
{
  if (!target.surface)
    return false;

  if (!m_cursorTheme || m_cursorThemeScale != scale) {
    if (m_cursorTheme)
      wl_cursor_theme_destroy(m_cursorTheme);

    int size = 24;
    if (const char* env = getenv("XCURSOR_SIZE")) {
      const int v = std::atoi(env);
      if (v > 0)
        size = v;
    }
    m_cursorTheme = wl_cursor_theme_load(getenv("XCURSOR_THEME"), size * scale, m_shm);
    m_cursorThemeScale = scale;
    if (!m_cursorTheme)
      return false;
  }

  wl_cursor* wlCursor = wl_cursor_theme_get_cursor(m_cursorTheme, get_cursor_theme_name(cursor));
  if (!wlCursor || wlCursor->image_count == 0)
    return false;

  wl_cursor_image* image = wlCursor->images[0];
  wl_buffer* buffer = wl_cursor_image_get_buffer(image);
  if (!buffer)
    return false;

  setTargetSurface(target,
                   target.surface,
                   int32_t(image->hotspot_x) / scale,
                   int32_t(image->hotspot_y) / scale);
  if (target.viewport)
    wp_viewport_set_destination(target.viewport, -1, -1);
  wl_surface_set_buffer_scale(target.surface, scale);
  wl_surface_attach(target.surface, buffer, 0, 0);
  wl_surface_damage_buffer(target.surface, 0, 0, int32_t(image->width), int32_t(image->height));
  wl_surface_commit(target.surface);
  return true;
}

void Wayland::setCustomCursor(const CursorTarget& target,
                              CursorWayland* cursor,
                              const WindowWayland* window)
{
  ShmBuffer& buf = cursor->buffer();
  if (!buf.buffer() || !target.surface)
    return;

  // With a fractional scale, show the image 1:1 on the output with a
  // viewport (like the window contents). A buffer scale would make
  // the compositor resample it (e.g. from 2x to 1.25x: blurry).
  CursorWayland::Scaled scaled;
  if (target.viewport && window->isFractional() && window->scale120() % 120 != 0 &&
      cursor->scaled(m_shm, window->scale120(), scaled)) {
    setTargetSurface(target, target.surface, scaled.logicalHotspot.x, scaled.logicalHotspot.y);
    wl_surface_set_buffer_scale(target.surface, 1);
    wp_viewport_set_destination(target.viewport, scaled.logicalSize.w, scaled.logicalSize.h);
    wl_surface_attach(target.surface, scaled.buffer->buffer(), 0, 0);
    wl_surface_damage_buffer(target.surface,
                             0,
                             0,
                             scaled.buffer->size().w,
                             scaled.buffer->size().h);
    wl_surface_commit(target.surface);
    return;
  }

  // The buffer size must be a multiple of the buffer scale.
  const int scale = window->cursorScale();
  const int bufferScale = (buf.size().w % scale == 0 && buf.size().h % scale == 0 ? scale : 1);

  setTargetSurface(target,
                   target.surface,
                   cursor->hotspot().x / bufferScale,
                   cursor->hotspot().y / bufferScale);
  if (target.viewport)
    wp_viewport_set_destination(target.viewport, -1, -1);
  wl_surface_set_buffer_scale(target.surface, bufferScale);
  wl_surface_attach(target.surface, buf.buffer(), 0, 0);
  wl_surface_damage_buffer(target.surface, 0, 0, buf.size().w, buf.size().h);
  wl_surface_commit(target.surface);
}

void Wayland::setLastPointerPosition(WindowWayland* window, const int32_t x, const int32_t y)
{
  m_lastPointerWindow = window;
  m_pointerX = x;
  m_pointerY = y;
}

// ---------------------------------------------------------------------
// Keyboard

void Wayland::onKeyboardKeymap(const uint32_t format, const int fd, const uint32_t size)
{
  if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !m_xkbContext) {
    close(fd);
    return;
  }

  void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (map == MAP_FAILED)
    return;

  xkb_keymap* keymap = xkb_keymap_new_from_string(m_xkbContext,
                                                  static_cast<const char*>(map),
                                                  XKB_KEYMAP_FORMAT_TEXT_V1,
                                                  XKB_KEYMAP_COMPILE_NO_FLAGS);
  munmap(map, size);
  if (!keymap) {
    LOG(ERROR, "WL: Cannot compile the keyboard keymap\n");
    return;
  }

  xkb_state* state = xkb_state_new(keymap);
  if (!state) {
    xkb_keymap_unref(keymap);
    return;
  }

  if (m_xkbState)
    xkb_state_unref(m_xkbState);
  if (m_xkbKeymap)
    xkb_keymap_unref(m_xkbKeymap);
  m_xkbKeymap = keymap;
  m_xkbState = state;
}

void Wayland::onKeyboardEnter(const uint32_t serial,
                              wl_surface* surface,
                              const std::vector<uint32_t>& keys)
{
  m_keyboardFocus = windowFromSurface(surface);
  if (!m_keyboardFocus)
    return;

  // The enter serial can be used to set the clipboard content before
  // any key is pressed.
  m_lastInputSerial = serial;

  // Keys already pressed when the window gets the focus.
  m_pressedScancodes.clear();
  m_spaceBarIsPressed = false;
  if (m_xkbState) {
    for (const uint32_t key : keys) {
      const xkb_keysym_t sym = xkb_state_key_get_one_sym(m_xkbState, key + 8);
      const KeyScancode scancode = wl_keysym_to_scancode(sym);
      if (scancode != kKeyNil)
        m_pressedScancodes.insert(scancode);
      if (sym == XKB_KEY_space)
        m_spaceBarIsPressed = true;
    }
  }

  if (!m_appFocus) {
    m_appFocus = true;
    Event ev;
    ev.setType(Event::AppEnter);
    os::queue_event(ev);
  }

  Event ev;
  ev.setType(Event::WindowEnter);
  m_keyboardFocus->queueEvent(ev);
}

void Wayland::onKeyboardLeave(const uint32_t serial, wl_surface* surface)
{
  stopRepeat();
  resetCompose();
  m_pressedScancodes.clear();
  m_spaceBarIsPressed = false;

  WindowWayland* window = windowFromSurface(surface);
  if (window) {
    Event ev;
    ev.setType(Event::WindowLeave);
    window->queueEvent(ev);
  }
  if (m_keyboardFocus == window)
    m_keyboardFocus = nullptr;

  // The focus can move from one of our windows to another one
  // (e.g. a menu), so we check if the app lost the focus after
  // dispatching all the events (see afterDispatch()).
  m_checkAppFocus = true;
}

void Wayland::connectionLost()
{
  const int err = wl_display_get_error(m_display);
  const wl_interface* iface = nullptr;
  uint32_t id = 0;
  const uint32_t code = (err == EPROTO ? wl_display_get_protocol_error(m_display, &iface, &id) : 0);
  if (err == EPROTO) {
    std::fprintf(stderr,
                 "Lost connection with the Wayland compositor: protocol error %u on %s#%u\n",
                 code,
                 iface ? iface->name : "?",
                 id);
    LOG(ERROR,
        "WL: Lost connection with the compositor: protocol error %u on %s#%u\n",
        code,
        iface ? iface->name : "?",
        id);
  }
  else {
    std::fprintf(stderr,
                 "Lost connection with the Wayland compositor: %s\n",
                 std::strerror(err ? err : errno));
    LOG(ERROR,
        "WL: Lost connection with the compositor: %s\n",
        std::strerror(err ? err : errno));
  }

  // We cannot show anything or ask to save (the data recovery has
  // the backups), and exit() would run static destructors that
  // release GPU resources after their Vulkan device.
  std::fflush(stderr);
  std::_Exit(EXIT_FAILURE);
}

void Wayland::afterDispatch()
{
  if (m_pendingActivation) {
    const bool allMapped = std::all_of(m_windows.begin(),
                                       m_windows.end(),
                                       [](const WindowWayland* w) { return w->isMapped(); });
    if (allMapped) {
      WindowWayland* window = m_pendingActivation;
      m_pendingActivation = nullptr;
      requestActivationToken(window);
    }
  }

  // The compositor wants us to render on another GPU (e.g. the main
  // window was moved to a monitor connected to an external GPU)
  if (m_gpuChanged) {
    m_gpuChanged = false;
    const dev_t gpu = preferredGpu();
    if (gpu != m_currentGpu) {
      m_currentGpu = gpu;
      LOG(INFO, "WL: The compositor prefers the GPU %u:%u\n", major(gpu), minor(gpu));
      for (WindowWayland* window : std::vector<WindowWayland*>(m_windows.begin(), m_windows.end()))
        window->onGpuChanged(gpu);
#if LAF_WAYLAND_VULKAN
      VulkanDevice::destroyUnused();
#endif
    }
  }

  if (m_checkAppFocus) {
    m_checkAppFocus = false;
    if (m_appFocus && !m_keyboardFocus) {
      m_appFocus = false;
      Event ev;
      ev.setType(Event::AppLeave);
      os::queue_event(ev);
    }
  }
}

void Wayland::setTextInput(WindowWayland* window, const bool state, const gfx::Point& caretPos)
{
  if (m_textInput != state)
    resetCompose();
  m_textInput = state;
  if (m_textInputIME)
    m_textInputIME->setState(window, state, caretPos);
}

void Wayland::resetCompose()
{
  if (m_composeState)
    xkb_compose_state_reset(m_composeState);
}

// Returns true if the key was consumed by a compose sequence.
bool Wayland::handleCompose(const uint32_t keycode, const uint32_t keysym)
{
  // Only in text fields: in other cases keys are shortcuts.
  if (!m_textInput || !m_composeState)
    return false;

  if (xkb_compose_state_feed(m_composeState, keysym) == XKB_COMPOSE_FEED_IGNORED)
    return false; // E.g. modifier keys

  switch (xkb_compose_state_get_status(m_composeState)) {
    case XKB_COMPOSE_NOTHING: return false;

    case XKB_COMPOSE_COMPOSING:
      // Show the dead key (selected) in the text field until the
      // sequence is completed.
      if (const int chr = get_dead_key_char(keysym))
        queueKeyEvent(Event::KeyDown, keycode, 0, chr, true);
      return true;

    case XKB_COMPOSE_COMPOSED: {
      char buf[64];
      const int n = xkb_compose_state_get_utf8(m_composeState, buf, sizeof(buf));
      xkb_compose_state_reset(m_composeState);
      if (n > 0) {
        for (const wchar_t chr :
             base::from_utf8(std::string(buf, std::min<size_t>(n, sizeof(buf) - 1))))
          queueKeyEvent(Event::KeyDown, keycode, 0, int(chr));
      }
      return true;
    }

    case XKB_COMPOSE_CANCELLED: xkb_compose_state_reset(m_composeState); return true;
  }
  return false;
}

void Wayland::queueKeyEvent(const Event::Type type,
                            const uint32_t keycode,
                            const int repeat,
                            const int unicodeChar,
                            const bool deadKey)
{
  if (!m_keyboardFocus || !m_xkbState || !m_xkbKeymap)
    return;

  // Get the first keysym (from the lowest shift level) that can be
  // converted to a scancode, as the X11 backend does with
  // XLookupKeysym().
  const xkb_layout_index_t layout = xkb_state_key_get_layout(m_xkbState, keycode);
  const xkb_level_index_t levels = xkb_keymap_num_levels_for_key(m_xkbKeymap, keycode, layout);
  xkb_keysym_t keysym = XKB_KEY_NoSymbol;
  KeyScancode scancode = kKeyNil;
  for (xkb_level_index_t level = 0; level < std::max(levels, 1u); ++level) {
    const xkb_keysym_t* syms = nullptr;
    const int n = xkb_keymap_key_get_syms_by_level(m_xkbKeymap, keycode, layout, level, &syms);
    if (n < 1)
      continue;
    keysym = syms[0];
    scancode = wl_keysym_to_scancode(keysym);
    if (scancode != kKeyNil)
      break;
  }

  Event ev;
  ev.setType(type);
  ev.setScancode(scancode);
  ev.setRepeat(repeat);

  if (unicodeChar >= 0) {
    ev.setUnicodeChar(unicodeChar);
    ev.setDeadKey(deadKey);
  }
  else if (type == Event::KeyDown) {
    const uint32_t unicode = xkb_state_key_get_utf32(m_xkbState, keycode);
    if (unicode)
      ev.setUnicodeChar(unicode);
  }

  ev.setModifiers(keyModifiers());

  KEY_TRACE("WL: %s keycode=%u keysym=0x%x scancode=%d unicode=0x%x\n",
            type == Event::KeyDown ? "KeyDown" : "KeyUp",
            keycode,
            keysym,
            scancode,
            ev.unicodeChar());

  m_keyboardFocus->queueEvent(ev);
}

void Wayland::onKeyboardKey(const uint32_t serial, const uint32_t key, const uint32_t state)
{
  if (!m_xkbState)
    return;

  const uint32_t keycode = key + 8; // evdev → xkb keycode
  const bool pressed = (state == WL_KEYBOARD_KEY_STATE_PRESSED);
  if (pressed)
    m_lastInputSerial = serial;

  const xkb_keysym_t sym = xkb_state_key_get_one_sym(m_xkbState, keycode);
  const KeyScancode scancode = wl_keysym_to_scancode(sym);
  if (scancode != kKeyNil) {
    if (pressed)
      m_pressedScancodes.insert(scancode);
    else
      m_pressedScancodes.erase(scancode);
  }
  if (sym == XKB_KEY_space)
    m_spaceBarIsPressed = pressed;

  if (!pressed || !handleCompose(keycode, sym))
    queueKeyEvent(pressed ? Event::KeyDown : Event::KeyUp, keycode, 0);

  // Key repeat is done by the client on Wayland.
  if (pressed) {
    if (m_repeatRate > 0 && m_repeatFd >= 0 && xkb_keymap_key_repeats(m_xkbKeymap, keycode)) {
      m_repeatKey = keycode;
      itimerspec ts = {};
      ts.it_value.tv_sec = m_repeatDelay / 1000;
      ts.it_value.tv_nsec = (m_repeatDelay % 1000) * 1000000L;
      const long interval = 1000000000L / m_repeatRate;
      ts.it_interval.tv_sec = interval / 1000000000L;
      ts.it_interval.tv_nsec = interval % 1000000000L;
      timerfd_settime(m_repeatFd, 0, &ts, nullptr);
    }
  }
  else if (keycode == m_repeatKey) {
    stopRepeat();
  }
}

void Wayland::handleRepeatTimer()
{
  uint64_t expirations = 0;
  if (read(m_repeatFd, &expirations, sizeof(expirations)) != sizeof(expirations))
    return;
  if (!m_repeatKey || !m_keyboardFocus)
    return;

  // Don't flood the queue if we were blocked for a while.
  expirations = std::min<uint64_t>(expirations, 4);
  for (uint64_t i = 0; i < expirations; ++i)
    queueKeyEvent(Event::KeyDown, m_repeatKey, 1);
}

void Wayland::stopRepeat()
{
  m_repeatKey = 0;
  if (m_repeatFd >= 0) {
    itimerspec ts = {};
    timerfd_settime(m_repeatFd, 0, &ts, nullptr);
  }
}

void Wayland::onKeyboardModifiers(const uint32_t depressed,
                                  const uint32_t latched,
                                  const uint32_t locked,
                                  const uint32_t group)
{
  if (m_xkbState)
    xkb_state_update_mask(m_xkbState, depressed, latched, locked, 0, 0, group);
}

void Wayland::onKeyboardRepeatInfo(const int32_t rate, const int32_t delay)
{
  m_repeatRate = rate;
  m_repeatDelay = delay;
  if (rate <= 0)
    stopRepeat();
}

bool Wayland::isKeyPressed(const KeyScancode scancode) const
{
  return m_pressedScancodes.find(scancode) != m_pressedScancodes.end();
}

KeyModifiers Wayland::keyModifiers() const
{
  KeyModifiers modifiers = kKeyNoneModifier;
  if (m_xkbState) {
    auto active = [this](const char* name) {
      return xkb_state_mod_name_is_active(m_xkbState, name, XKB_STATE_MODS_EFFECTIVE) > 0;
    };
    if (active(XKB_MOD_NAME_SHIFT))
      modifiers |= kKeyShiftModifier;
    if (active(XKB_MOD_NAME_CTRL))
      modifiers |= kKeyCtrlModifier;
    if (active(XKB_MOD_NAME_ALT))
      modifiers |= kKeyAltModifier;
    if (active(XKB_MOD_NAME_LOGO))
      modifiers |= kKeyWinModifier;
  }
  if (m_spaceBarIsPressed)
    modifiers |= kKeySpaceModifier;
  return modifiers;
}

} // namespace os
