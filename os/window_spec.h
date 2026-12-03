// LAF OS Library
// Copyright (C) 2019-2024  Igara Studio S.A.
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifndef OS_WINDOW_SPEC_H_INCLUDED
#define OS_WINDOW_SPEC_H_INCLUDED
#pragma once

#include "gfx/rect.h"
#include "gfx/size.h"
#include "os/screen.h"

namespace os {

class Window;

class WindowSpec {
public:
  // Position of the window by default
  // What the window is used for. Platforms where the app cannot place
  // windows by itself (Wayland) need to know it to create the right
  // kind of native surface (e.g. a menu is positioned relative to its
  // parent window and is closed when clicking outside). Other
  // platforms ignore it.
  enum class Kind {
    Normal,  // A regular top-level window
    Dialog,  // A dialog of the parent window
    Utility, // A floating tool window of the parent window
    Menu,    // A menu (or submenu) that grabs the input
    Popup,   // A popup (e.g. a combobox list) that grabs the input
    Tooltip, // A tooltip (doesn't take the input)
  };

  // Where a menu or popup prefers to be relative to its anchor (see
  // popupAnchor()).
  enum class PopupSide {
    // (Names that aren't X11 macros like None or Below)
    NoAnchor,      // Exactly at frame() (the compositor may only slide it)
    AtPoint,       // Down and right of the anchor (a point, e.g. a context menu)
    BelowAnchor,   // Below the anchor (e.g. a menu bar item or a combobox)
    RightOfAnchor, // Right of the anchor (e.g. a submenu next to its parent menu)
  };

  enum class Position {
    Default,     // Default position selected by the OS (e.g. on Windows it is CW_USEDEFAULT)
    Frame,       // Position the window in the exact frame() coordinates
    ContentRect, // Position the window leaving the client area origin in the exact contentRect()
                 // coordinates
    Center,
  };

  WindowSpec() {}

  WindowSpec(int width, int height, int scale = 1)
    : m_contentRect(0, 0, width, height)
    , m_scale(scale)
  {
  }

  Kind kind() const { return m_kind; }
  void kind(const Kind k) { m_kind = k; }

  Position position() const { return m_position; }
  bool titled() const { return m_titled; }
  bool borderless() const { return m_borderless; }
  bool closable() const { return m_closable; }
  bool maximizable() const { return m_maximizable; }
  bool minimizable() const { return m_minimizable; }
  bool resizable() const { return m_resizable; }
  bool floating() const { return m_floating; }
  bool transparent() const { return m_transparent; }
  bool modal() const { return m_modal; }

  // Parent window used for floating windows
  Window* parent() const { return m_parent; }

  void position(const Position p) { m_position = p; }
  void titled(const bool s) { m_titled = s; }
  void borderless(const bool s) { m_borderless = s; }
  void closable(const bool s) { m_closable = s; }
  void maximizable(const bool s) { m_maximizable = s; }
  void minimizable(const bool s) { m_minimizable = s; }
  void resizable(const bool s) { m_resizable = s; }
  void floating(const bool s) { m_floating = s; }
  void transparent(const bool s) { m_transparent = s; }
  void parent(Window* p) { m_parent = p; }
  void modal(const bool s) { m_modal = s; }

  // Option to ignore tablet options and avoid calling WTOpen() for
  // each single window (e.g. tooltips don't need the tablet).
#if LAF_WINDOWS
  bool useTabletOptions() const { return m_useTabletOptions; }
  void useTabletOptions(const bool s) { m_useTabletOptions = s; }
#endif

  const gfx::Rect& frame() const { return m_frame; }
  const gfx::Rect& contentRect() const { return m_contentRect; }
  int scale() const { return m_scale; }
  const ScreenRef& screen() const { return m_screen; }

  // What a menu/popup is attached to (in screen coordinates, like
  // frame()) and on which side it prefers to be. Platforms where the
  // compositor places popups (Wayland) put it there and flip it to the
  // other side (or slide it) if it doesn't fit on the screen, which the
  // app cannot know because it doesn't know where its window is.
  // Ignored on other platforms (frame() is used).
  const gfx::Rect& popupAnchor() const { return m_popupAnchor; }
  PopupSide popupSide() const { return m_popupSide; }
  void popupAnchor(const gfx::Rect& anchor, const PopupSide side)
  {
    m_popupAnchor = anchor;
    m_popupSide = side;
  }

  void frame(const gfx::Rect& frame) { m_frame = frame; }
  void contentRect(const gfx::Rect& contentRect) { m_contentRect = contentRect; }
  void scale(const int scale) { m_scale = scale; }
  void screen(const ScreenRef& screen) { m_screen = screen; }

private:
  Kind m_kind = Kind::Normal;
  Position m_position = Position::Default;
  bool m_titled = true;
  bool m_borderless = false;
  bool m_closable = true;
  bool m_maximizable = true;
  bool m_minimizable = true;
  bool m_resizable = true;
  bool m_floating = false;
  bool m_transparent = false;
  bool m_modal = false;
  gfx::Rect m_frame;
  gfx::Rect m_popupAnchor;
  PopupSide m_popupSide = PopupSide::NoAnchor;
  gfx::Rect m_contentRect;
  int m_scale = 1;
  ScreenRef m_screen;
  Window* m_parent = nullptr;
#if LAF_WINDOWS
  bool m_useTabletOptions = true;
#endif
};

} // namespace os

#endif
