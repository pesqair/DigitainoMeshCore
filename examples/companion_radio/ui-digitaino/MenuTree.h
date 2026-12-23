#pragma once

// The section menu and the quick-actions menu. Pure: menuKey() only reports
// which action was picked, the caller performs it.

#include "UIKit.h"

enum MenuAction : uint8_t {
  ACT_NONE,
  ACT_MESSAGES,
  ACT_QUICK_MSG,
  ACT_CONTACTS,
  ACT_SIGNALS,
  ACT_NEARBY,
  ACT_RECENT,
  ACT_ADVERT,
  ACT_WEATHER,
  ACT_GPS,
  ACT_NAV,
  ACT_RADIO,
  ACT_PACKETS,
  ACT_SETTINGS,
  ACT_POWER_OFF,
  ACT_TOGGLE_MUTE,
  ACT_TOGGLE_GPS,
  ACT_PROBE,
};

enum MenuRoot : uint8_t { MENU_MAIN, MENU_QUICK_ACTIONS };

struct MenuContext {
  uint16_t unread;
  bool muted;
  bool gps_on;
  bool weather_available;
  const char* root_right;   // header text at the root instead of "1/7", may be NULL
};

static const uint8_t MENU_MAX_DEPTH = 2;

struct MenuState {
  uint8_t depth;                            // 0 = root, 1 = in a submenu
  uint8_t menu[MENU_MAX_DEPTH];             // which menu is open at each level
  uikit::ListState list[MENU_MAX_DEPTH];    // counts and selections skip hidden rows
};

struct MenuResult {
  enum Kind : uint8_t { NONE, ACTION, EXIT } kind;
  MenuAction action;                        // ACT_NONE unless kind is ACTION
};

void menuInit(MenuState& s, MenuRoot root, const MenuContext& ctx);
// Draws only y >= 14; the caller draws the status bar.
void renderMenu(DisplayDriver& d, const MenuState& s, const MenuContext& ctx);
MenuResult menuKey(MenuState& s, char key, const MenuContext& ctx);
