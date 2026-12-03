// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WAYLAND_TEXT_INPUT_INCLUDED
#define OS_WAYLAND_TEXT_INPUT_INCLUDED
#pragma once

#include "gfx/point.h"

#include <cstdint>
#include <string>

struct wl_seat;
struct wl_surface;
struct zwp_text_input_manager_v3;
struct zwp_text_input_v3;

namespace os {

class Wayland;
class WindowWayland;

// Input methods (IME) through text-input-v3: when a text field has the
// focus we enable the text input and tell the compositor where the
// caret is (to show the candidates window there), and the committed
// text is received as KeyDown events with unicode characters.
//
// The preedit (text being composed) is shown by inserting it in the
// text field as regular characters (the last one marked as a dead key,
// so it's shown selected), and removing it with backspaces when it
// changes or the text is committed (laf has no preedit API).
class TextInputWayland {
public:
  TextInputWayland(Wayland* wl, zwp_text_input_manager_v3* manager, wl_seat* seat);
  ~TextInputWayland();

  // Called when a text field gets/loses the focus. caretPos is in
  // buffer pixels relative to the window.
  void setState(WindowWayland* window, bool enabled, const gfx::Point& caretPos);
  void forgetWindow(WindowWayland* window);

  // Listener callbacks
  void onEnter(wl_surface* surface);
  void onLeave(wl_surface* surface);
  void onCommitString(const char* text);
  void onPreeditString(const char* text);
  void onDone(uint32_t serial);

private:
  void apply();
  void queueChar(int unicodeChar, bool deadKey);
  void queueBackspace();

  Wayland* m_wl;
  zwp_text_input_v3* m_textInput = nullptr;
  WindowWayland* m_focus = nullptr;  // Window with the text-input focus
  WindowWayland* m_window = nullptr; // Window where a text field is active
  bool m_wanted = false;             // A text field is active
  bool m_enabled = false;            // We sent enable()
  gfx::Point m_caretPos;
  gfx::Point m_sentCaretPos; // Cursor rectangle of the last commit()
  std::string m_pendingCommit;
  std::string m_pendingPreedit;
  std::wstring m_shownPreedit; // Preedit inserted in the field
};

} // namespace os

#endif
