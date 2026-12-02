// LAF OS Library
// Copyright (C) 2026  Thomas Mathews
//
// This file is released under the terms of the MIT license.
// Read LICENSE.txt for more information.

#ifdef HAVE_CONFIG_H
  #include "config.h"
#endif

#include "os/wayland/keys.h"

#include <xkbcommon/xkbcommon-keysyms.h>

namespace os {

// Keysym values are shared by X11 and xkbcommon, so this table is the
// same mapping as os/x11/keys.cpp written with XKB_KEY_* names.
KeyScancode wl_keysym_to_scancode(const xkb_keysym_t keysym)
{
  switch (keysym) {
    case XKB_KEY_BackSpace:    return kKeyBackspace;
    case XKB_KEY_Tab:          return kKeyTab;
    case XKB_KEY_Linefeed:     return kKeyEnter;
    case XKB_KEY_Clear:        return kKeyDel;
    case XKB_KEY_Return:       return kKeyEnter;
    case XKB_KEY_Pause:
    case XKB_KEY_Break:        return kKeyPause;
    case XKB_KEY_Scroll_Lock:  return kKeyScrLock;
    case XKB_KEY_Escape:       return kKeyEsc;
    case XKB_KEY_Delete:       return kKeyDel;
    case XKB_KEY_Home:         return kKeyHome;
    case XKB_KEY_Left:         return kKeyLeft;
    case XKB_KEY_Up:           return kKeyUp;
    case XKB_KEY_Right:        return kKeyRight;
    case XKB_KEY_Down:         return kKeyDown;
    case XKB_KEY_Page_Up:      return kKeyPageUp;
    case XKB_KEY_Page_Down:    return kKeyPageDown;
    case XKB_KEY_End:          return kKeyEnd;
    case XKB_KEY_Sys_Req:
    case XKB_KEY_Print:        return kKeyPrtscr;
    case XKB_KEY_Insert:       return kKeyInsert;
    case XKB_KEY_Menu:         return kKeyMenu;
    case XKB_KEY_Num_Lock:     return kKeyNumLock;
    case XKB_KEY_KP_Space:     return kKeySpace;
    case XKB_KEY_KP_Tab:       return kKeyTab;
    case XKB_KEY_KP_Enter:     return kKeyEnterPad;
    case XKB_KEY_KP_0:
    case XKB_KEY_KP_Insert:    return kKey0Pad;
    case XKB_KEY_KP_1:
    case XKB_KEY_KP_End:       return kKey1Pad;
    case XKB_KEY_KP_2:
    case XKB_KEY_KP_Down:      return kKey2Pad;
    case XKB_KEY_KP_3:
    case XKB_KEY_KP_Page_Down: return kKey3Pad;
    case XKB_KEY_KP_4:
    case XKB_KEY_KP_Left:      return kKey4Pad;
    case XKB_KEY_KP_5:
    case XKB_KEY_KP_Begin:     return kKey5Pad;
    case XKB_KEY_KP_6:
    case XKB_KEY_KP_Right:     return kKey6Pad;
    case XKB_KEY_KP_7:
    case XKB_KEY_KP_Home:      return kKey7Pad;
    case XKB_KEY_KP_8:
    case XKB_KEY_KP_Up:        return kKey8Pad;
    case XKB_KEY_KP_9:
    case XKB_KEY_KP_Page_Up:   return kKey9Pad;
    case XKB_KEY_KP_Decimal:
    case XKB_KEY_KP_Delete:    return kKeyDelPad;
    case XKB_KEY_KP_Equal:     return kKeyEqualsPad;
    case XKB_KEY_KP_Multiply:  return kKeyAsterisk;
    case XKB_KEY_KP_Add:       return kKeyPlusPad;
    case XKB_KEY_KP_Subtract:  return kKeyMinusPad;
    case XKB_KEY_KP_Divide:    return kKeySlashPad;
    case XKB_KEY_F1:           return kKeyF1;
    case XKB_KEY_F2:           return kKeyF2;
    case XKB_KEY_F3:           return kKeyF3;
    case XKB_KEY_F4:           return kKeyF4;
    case XKB_KEY_F5:           return kKeyF5;
    case XKB_KEY_F6:           return kKeyF6;
    case XKB_KEY_F7:           return kKeyF7;
    case XKB_KEY_F8:           return kKeyF8;
    case XKB_KEY_F9:           return kKeyF9;
    case XKB_KEY_F10:          return kKeyF10;
    case XKB_KEY_F11:          return kKeyF11;
    case XKB_KEY_F12:          return kKeyF12;
    case XKB_KEY_Shift_L:      return kKeyLShift;
    case XKB_KEY_Shift_R:      return kKeyRShift;
    case XKB_KEY_Control_L:    return kKeyLControl;
    case XKB_KEY_Control_R:    return kKeyRControl;
    case XKB_KEY_Caps_Lock:    return kKeyCapsLock;
    case XKB_KEY_Alt_L:        return kKeyAlt;
    case XKB_KEY_Alt_R:        return kKeyAltGr;
    case XKB_KEY_Meta_L:
    case XKB_KEY_Super_L:      return kKeyLWin;
    case XKB_KEY_Meta_R:
    case XKB_KEY_Super_R:      return kKeyRWin;
    case XKB_KEY_space:        return kKeySpace;
    case XKB_KEY_apostrophe:   return kKeyQuote;
    case XKB_KEY_comma:        return kKeyComma;
    case XKB_KEY_minus:        return kKeyMinus;
    case XKB_KEY_period:       return kKeyStop;
    case XKB_KEY_slash:        return kKeySlash;
    case XKB_KEY_0:            return kKey0;
    case XKB_KEY_1:            return kKey1;
    case XKB_KEY_2:            return kKey2;
    case XKB_KEY_3:            return kKey3;
    case XKB_KEY_4:            return kKey4;
    case XKB_KEY_5:            return kKey5;
    case XKB_KEY_6:            return kKey6;
    case XKB_KEY_7:            return kKey7;
    case XKB_KEY_8:            return kKey8;
    case XKB_KEY_9:            return kKey9;
    case XKB_KEY_semicolon:    return kKeyColon;
    case XKB_KEY_less:         return kKeyBackslash2;
    case XKB_KEY_A:            return kKeyA;
    case XKB_KEY_B:            return kKeyB;
    case XKB_KEY_C:            return kKeyC;
    case XKB_KEY_D:            return kKeyD;
    case XKB_KEY_E:            return kKeyE;
    case XKB_KEY_F:            return kKeyF;
    case XKB_KEY_G:            return kKeyG;
    case XKB_KEY_H:            return kKeyH;
    case XKB_KEY_I:            return kKeyI;
    case XKB_KEY_J:            return kKeyJ;
    case XKB_KEY_K:            return kKeyK;
    case XKB_KEY_L:            return kKeyL;
    case XKB_KEY_M:            return kKeyM;
    case XKB_KEY_N:            return kKeyN;
    case XKB_KEY_O:            return kKeyO;
    case XKB_KEY_P:            return kKeyP;
    case XKB_KEY_Q:            return kKeyQ;
    case XKB_KEY_R:            return kKeyR;
    case XKB_KEY_S:            return kKeyS;
    case XKB_KEY_T:            return kKeyT;
    case XKB_KEY_U:            return kKeyU;
    case XKB_KEY_V:            return kKeyV;
    case XKB_KEY_W:            return kKeyW;
    case XKB_KEY_X:            return kKeyX;
    case XKB_KEY_Y:            return kKeyY;
    case XKB_KEY_Z:            return kKeyZ;
    case XKB_KEY_bracketleft:  return kKeyOpenbrace;
    case XKB_KEY_backslash:    return kKeyBackslash;
    case XKB_KEY_bracketright: return kKeyClosebrace;
    case XKB_KEY_grave:        return kKeyTilde;
    case XKB_KEY_a:            return kKeyA;
    case XKB_KEY_b:            return kKeyB;
    case XKB_KEY_c:            return kKeyC;
    case XKB_KEY_d:            return kKeyD;
    case XKB_KEY_e:            return kKeyE;
    case XKB_KEY_f:            return kKeyF;
    case XKB_KEY_g:            return kKeyG;
    case XKB_KEY_h:            return kKeyH;
    case XKB_KEY_i:            return kKeyI;
    case XKB_KEY_j:            return kKeyJ;
    case XKB_KEY_k:            return kKeyK;
    case XKB_KEY_l:            return kKeyL;
    case XKB_KEY_m:            return kKeyM;
    case XKB_KEY_n:            return kKeyN;
    case XKB_KEY_o:            return kKeyO;
    case XKB_KEY_p:            return kKeyP;
    case XKB_KEY_q:            return kKeyQ;
    case XKB_KEY_r:            return kKeyR;
    case XKB_KEY_s:            return kKeyS;
    case XKB_KEY_t:            return kKeyT;
    case XKB_KEY_u:            return kKeyU;
    case XKB_KEY_v:            return kKeyV;
    case XKB_KEY_w:            return kKeyW;
    case XKB_KEY_x:            return kKeyX;
    case XKB_KEY_y:            return kKeyY;
    case XKB_KEY_z:            return kKeyZ;
  }
  return kKeyNil;
}

int wl_get_unicode_from_scancode(const KeyScancode scancode)
{
  switch (scancode) {
    case kKeyEqualsPad:  return '=';
    case kKeyAsterisk:   return '*';
    case kKeyPlusPad:    return '+';
    case kKeyMinusPad:   return '-';
    case kKeySlashPad:   return '/';
    case kKeySpace:      return ' ';
    case kKeyQuote:      return '\'';
    case kKeyComma:      return ',';
    case kKeyMinus:      return '-';
    case kKeyStop:       return '.';
    case kKeySlash:      return '/';
    case kKey0:
    case kKey0Pad:       return '0';
    case kKey1:
    case kKey1Pad:       return '1';
    case kKey2:
    case kKey2Pad:       return '2';
    case kKey3:
    case kKey3Pad:       return '3';
    case kKey4:
    case kKey4Pad:       return '4';
    case kKey5:
    case kKey5Pad:       return '5';
    case kKey6:
    case kKey6Pad:       return '6';
    case kKey7:
    case kKey7Pad:       return '7';
    case kKey8:
    case kKey8Pad:       return '8';
    case kKey9:
    case kKey9Pad:       return '9';
    case kKeyColon:      return ':';
    case kKeyBackslash:
    case kKeyBackslash2: return '\\';
    case kKeyOpenbrace:  return '[';
    case kKeyClosebrace: return ']';
    case kKeyTilde:      return '~';
    case kKeyA:          return 'a';
    case kKeyB:          return 'b';
    case kKeyC:          return 'c';
    case kKeyD:          return 'd';
    case kKeyE:          return 'e';
    case kKeyF:          return 'f';
    case kKeyG:          return 'g';
    case kKeyH:          return 'h';
    case kKeyI:          return 'i';
    case kKeyJ:          return 'j';
    case kKeyK:          return 'k';
    case kKeyL:          return 'l';
    case kKeyM:          return 'm';
    case kKeyN:          return 'n';
    case kKeyO:          return 'o';
    case kKeyP:          return 'p';
    case kKeyQ:          return 'q';
    case kKeyR:          return 'r';
    case kKeyS:          return 's';
    case kKeyT:          return 't';
    case kKeyU:          return 'u';
    case kKeyV:          return 'v';
    case kKeyW:          return 'w';
    case kKeyX:          return 'x';
    case kKeyY:          return 'y';
    case kKeyZ:          return 'z';
    default:             return 0;
  }
}

} // namespace os
