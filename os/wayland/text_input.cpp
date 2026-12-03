// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/text_input.h"

#include "base/string.h"
#include "os/event.h"
#include "os/wayland/wayland.h"
#include "os/wayland/window.h"

#include "text-input-unstable-v3-client-protocol.h"

#include <wayland-client.h>

namespace os {

namespace {

// Filled field by field: newer versions of the protocol have more
// events (we bind version 1).
zwp_text_input_v3_listener make_listener()
{
  zwp_text_input_v3_listener l = {};
  l.enter = [](void* data, zwp_text_input_v3*, wl_surface* surface) {
    static_cast<TextInputWayland*>(data)->onEnter(surface);
  };
  l.leave = [](void* data, zwp_text_input_v3*, wl_surface* surface) {
    static_cast<TextInputWayland*>(data)->onLeave(surface);
  };
  l.preedit_string = [](void* data, zwp_text_input_v3*, const char* text, int32_t, int32_t) {
    static_cast<TextInputWayland*>(data)->onPreeditString(text);
  };
  l.commit_string = [](void* data, zwp_text_input_v3*, const char* text) {
    static_cast<TextInputWayland*>(data)->onCommitString(text);
  };
  l.delete_surrounding_text = [](void*, zwp_text_input_v3*, uint32_t, uint32_t) {};
  l.done = [](void* data, zwp_text_input_v3*, uint32_t serial) {
    static_cast<TextInputWayland*>(data)->onDone(serial);
  };
  return l;
}

const zwp_text_input_v3_listener g_listener = make_listener();

} // anonymous namespace

TextInputWayland::TextInputWayland(Wayland* wl, zwp_text_input_manager_v3* manager, wl_seat* seat)
  : m_wl(wl)
{
  m_textInput = zwp_text_input_manager_v3_get_text_input(manager, seat);
  zwp_text_input_v3_add_listener(m_textInput, &g_listener, this);
}

TextInputWayland::~TextInputWayland()
{
  if (m_textInput)
    zwp_text_input_v3_destroy(m_textInput);
}

void TextInputWayland::setState(WindowWayland* window,
                                const bool enabled,
                                const gfx::Point& caretPos)
{
  m_window = window;
  m_wanted = enabled;
  m_caretPos = caretPos;
  apply();
}

void TextInputWayland::forgetWindow(WindowWayland* window)
{
  if (m_focus == window)
    m_focus = nullptr;
  if (m_window == window) {
    m_window = nullptr;
    m_wanted = false;
  }
}

void TextInputWayland::apply()
{
  const bool enable = (m_wanted && m_focus && m_focus == m_window);

  if (enable) {
    // enable() resets the state, so we send it only once and then
    // update the cursor rectangle.
    if (!m_enabled) {
      zwp_text_input_v3_enable(m_textInput);
      zwp_text_input_v3_set_content_type(m_textInput,
                                         ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE,
                                         ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
      m_enabled = true;
    }
    // Commit only changes: input methods answer each commit (e.g.
    // sending the preedit again), and showing that preedit moves the
    // caret, so committing every time is an endless loop (and the
    // compositor disconnects us when its event buffer fills up).
    else if (m_caretPos == m_sentCaretPos) {
      return;
    }
    const double f = m_focus->scaleFactor();
    zwp_text_input_v3_set_cursor_rectangle(m_textInput,
                                           int32_t(m_caretPos.x / f),
                                           int32_t(m_caretPos.y / f),
                                           1,
                                           1);
    zwp_text_input_v3_commit(m_textInput);
    m_sentCaretPos = m_caretPos;
  }
  else if (m_enabled) {
    // The field lost the focus: we cannot remove the preedit we
    // inserted (the next field would receive the backspaces).
    m_shownPreedit.clear();
    m_pendingPreedit.clear();
    zwp_text_input_v3_disable(m_textInput);
    zwp_text_input_v3_commit(m_textInput);
    m_enabled = false;
  }
  wl_display_flush(m_wl->display());
}

void TextInputWayland::onEnter(wl_surface* surface)
{
  m_focus = m_wl->windowFromSurface(surface);
  // The state is reset on enter, we have to enable it again.
  m_enabled = false;
  apply();
}

void TextInputWayland::onLeave(wl_surface* surface)
{
  if (m_focus == m_wl->windowFromSurface(surface))
    m_focus = nullptr;
  m_enabled = false;
  m_pendingCommit.clear();
  m_pendingPreedit.clear();
  m_shownPreedit.clear();
}

void TextInputWayland::onCommitString(const char* text)
{
  m_pendingCommit = (text ? text : "");
}

void TextInputWayland::onPreeditString(const char* text)
{
  m_pendingPreedit = (text ? text : "");
}

void TextInputWayland::queueChar(const int unicodeChar, const bool deadKey)
{
  Event ev;
  ev.setType(Event::KeyDown);
  ev.setScancode(kKeyNil);
  ev.setUnicodeChar(base::codepoint_t(unicodeChar));
  ev.setDeadKey(deadKey);
  ev.setModifiers(kKeyNoneModifier);
  m_focus->queueEvent(ev);
}

void TextInputWayland::queueBackspace()
{
  Event ev;
  ev.setType(Event::KeyDown);
  ev.setScancode(kKeyBackspace);
  ev.setModifiers(kKeyNoneModifier);
  m_focus->queueEvent(ev);
  ev.setType(Event::KeyUp);
  m_focus->queueEvent(ev);
}

void TextInputWayland::onDone(uint32_t)
{
  // A done event applies the pending state: the preedit is replaced
  // (or removed if no preedit_string was sent), then the committed text
  // is inserted.
  const std::string commit = std::move(m_pendingCommit);
  const std::string preedit = std::move(m_pendingPreedit);
  m_pendingCommit.clear();
  m_pendingPreedit.clear();
  if (!m_focus)
    return;

  // Input methods send the same preedit again (e.g. when the cursor
  // rectangle changes): replacing it would move the caret again.
  const std::wstring chars = base::from_utf8(preedit);
  if (commit.empty() && chars == m_shownPreedit)
    return;

  // Remove the previous preedit
  for (size_t i = 0; i < m_shownPreedit.size(); ++i)
    queueBackspace();

  // Each committed character is sent as a KeyDown event (as the
  // Windows IME and macOS do).
  for (const wchar_t chr : base::from_utf8(commit))
    queueChar(int(chr), false);

  // Show the new preedit
  for (size_t i = 0; i < chars.size(); ++i)
    queueChar(int(chars[i]), i + 1 == chars.size());
  m_shownPreedit = chars;
}

} // namespace os
