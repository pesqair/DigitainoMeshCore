#include "MenuTree.h"

#include <stdio.h>

using namespace uikit;

// Indexes into MENUS. The first two match MenuRoot.
enum MenuId : uint8_t { M_MAIN = MENU_MAIN, M_QUICK = MENU_QUICK_ACTIONS, M_MESSAGES, M_NODES, M_LOCATION, M_RADIO };

struct MenuItem {
  const char* label;
  MenuAction action;   // ACT_NONE: opens submenu
  uint8_t submenu;
};

struct MenuDef {
  const char* title;
  const MenuItem* items;
  uint8_t count;
};

static const MenuItem MAIN_ITEMS[] = {
  { "Messages",   ACT_NONE,      M_MESSAGES },
  { "Mesh nodes", ACT_NONE,      M_NODES },
  { "Weather",    ACT_WEATHER,   0 },
  { "Location",   ACT_NONE,      M_LOCATION },
  { "Radio",      ACT_NONE,      M_RADIO },
  { "Settings",   ACT_SETTINGS,  0 },
  { "Power off",  ACT_POWER_OFF, 0 },
};

// The first two labels depend on the context, see itemLabel()
static const MenuItem QUICK_ITEMS[] = {
  { "Mute",         ACT_TOGGLE_MUTE, 0 },
  { "GPS on",       ACT_TOGGLE_GPS,  0 },
  { "Signal probe", ACT_PROBE,       0 },
  { "Send advert",  ACT_ADVERT,      0 },
  { "Power off",    ACT_POWER_OFF,   0 },
};

static const MenuItem MESSAGES_ITEMS[] = {
  { "Chats",          ACT_MESSAGES,  0 },
  { "Quick messages", ACT_QUICK_MSG, 0 },
};

static const MenuItem NODES_ITEMS[] = {
  { "Contacts",       ACT_CONTACTS, 0 },
  { "Signals",        ACT_SIGNALS,  0 },
  { "Nearby scan",    ACT_NEARBY,   0 },
  { "Recently heard", ACT_RECENT,   0 },
  { "Send advert",    ACT_ADVERT,   0 },
};

static const MenuItem LOCATION_ITEMS[] = {
  { "GPS",        ACT_GPS, 0 },
  { "Navigation", ACT_NAV, 0 },
};

static const MenuItem RADIO_ITEMS[] = {
  { "Radio status", ACT_RADIO,   0 },
  { "Packet log",   ACT_PACKETS, 0 },
};

#define MENU_DEF(title, items) { title, items, (uint8_t)(sizeof(items) / sizeof(items[0])) }
static const MenuDef MENUS[] = {   // indexed by MenuId
  MENU_DEF("Menu", MAIN_ITEMS),
  MENU_DEF("Quick actions", QUICK_ITEMS),
  MENU_DEF("Messages", MESSAGES_ITEMS),
  MENU_DEF("Mesh nodes", NODES_ITEMS),
  MENU_DEF("Location", LOCATION_ITEMS),
  MENU_DEF("Radio", RADIO_ITEMS),
};
#undef MENU_DEF

static bool itemVisible(const MenuItem& it, const MenuContext& ctx) {
  return it.action != ACT_WEATHER || ctx.weather_available;
}

static const char* itemLabel(const MenuItem& it, const MenuContext& ctx) {
  if (it.action == ACT_TOGGLE_MUTE) return ctx.muted ? "Unmute" : "Mute";
  if (it.action == ACT_TOGGLE_GPS) return ctx.gps_on ? "GPS off" : "GPS on";
  return it.label;
}

static uint8_t visibleCount(const MenuDef& def, const MenuContext& ctx) {
  uint8_t n = 0;
  for (uint8_t i = 0; i < def.count; i++) n += itemVisible(def.items[i], ctx);
  return n;
}

// The n-th row that is not hidden, or NULL
static const MenuItem* visibleItem(const MenuDef& def, const MenuContext& ctx, uint8_t n) {
  for (uint8_t i = 0; i < def.count; i++) {
    if (itemVisible(def.items[i], ctx) && n-- == 0) return &def.items[i];
  }
  return NULL;
}

static void openMenu(MenuState& s, uint8_t depth, uint8_t menu, const MenuContext& ctx) {
  s.depth = depth;
  s.menu[depth] = menu;
  s.list[depth].count = visibleCount(MENUS[menu], ctx);
  s.list[depth].sel = 0;
  s.list[depth].top = 0;
}

void menuInit(MenuState& s, MenuRoot root, const MenuContext& ctx) {
  memset(&s, 0, sizeof(s));
  openMenu(s, 0, root, ctx);
}

void renderMenu(DisplayDriver& d, const MenuState& s, const MenuContext& ctx) {
  const MenuDef& def = MENUS[s.menu[s.depth]];
  ListState list = s.list[s.depth];
  listClamp(list, visibleCount(def, ctx), LIST_ROWS);

  char buf[12];
  snprintf(buf, sizeof(buf), "%u/%u", list.sel + 1u, (unsigned)list.count);
  drawHeader(d, def.title, s.depth == 0 && ctx.root_right ? ctx.root_right : buf);

  for (uint8_t row = 0; row < LIST_ROWS; row++) {
    const MenuItem* it = visibleItem(def, ctx, list.top + row);
    if (!it) break;
    buf[0] = 0;
    if (it->submenu == M_MESSAGES && ctx.unread > 0) {
      if (ctx.unread > 99) strcpy(buf, "99+");
      else snprintf(buf, sizeof(buf), "%u", (unsigned)ctx.unread);
    }
    drawListRow(d, row, list.top + row == list.sel, itemLabel(*it, ctx), buf);
  }
}

MenuResult menuKey(MenuState& s, char key, const MenuContext& ctx) {
  MenuResult res = { MenuResult::NONE, ACT_NONE };
  const MenuDef& def = MENUS[s.menu[s.depth]];
  ListState& list = s.list[s.depth];
  listClamp(list, visibleCount(def, ctx), LIST_ROWS);
  if (listKey(list, key, LIST_ROWS)) return res;

  uint8_t k = (uint8_t)key;
  if (k == KEY_CANCEL) {
    if (s.depth > 0) s.depth--;
    else res.kind = MenuResult::EXIT;
  } else if (k == KEY_ENTER) {
    const MenuItem* it = visibleItem(def, ctx, list.sel);
    if (it && it->action != ACT_NONE) {
      res.kind = MenuResult::ACTION;
      res.action = it->action;
    } else if (it && s.depth + 1 < MENU_MAX_DEPTH) {
      openMenu(s, s.depth + 1, it->submenu, ctx);
    }
  }
  return res;
}
