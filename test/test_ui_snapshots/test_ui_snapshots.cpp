#include <gtest/gtest.h>
#include <stdlib.h>
#include <filesystem>
#include <string>
#include "Dashboard.h"
#include "FramebufferDisplay.h"
#include "MenuTree.h"
#include "UIKit.h"

using namespace uikit;

// PNGs go to $UI_SNAPSHOT_DIR, or .pio/ui-snapshots (pio runs tests from the repo root)
static void snapshot(const FramebufferDisplay& d, const char* name) {
  const char* env = getenv("UI_SNAPSHOT_DIR");
  std::filesystem::path dir = env && *env ? env : ".pio/ui-snapshots";
  std::filesystem::create_directories(dir);
  EXPECT_TRUE(d.writePng((dir / (std::string(name) + ".png")).string())) << name;
  EXPECT_EQ(0, d.oob_writes) << name;
}

static const char K_UP = (char)KEY_UP, K_DOWN = (char)KEY_DOWN, K_LEFT = (char)KEY_LEFT, K_RIGHT = (char)KEY_RIGHT;
static const char K_ENTER = (char)KEY_ENTER, K_BACK = (char)KEY_CANCEL;

// ---- Dashboard ----

static void setRepeater(DashRepeater& r, uint8_t id, int rx, DashTxState st, int tx, uint32_t age) {
  r.id = id;
  r.rx_bars = rx;
  r.tx_state = st;
  r.tx_bars = tx;
  r.age_s = age;
}

static DashModel typicalModel() {
  DashModel m = {};
  m.time_valid = true;
  m.hour = 14;
  m.minute = 32;
  m.batt_percent = 78;
  m.unread = 3;
  m.message_count = 2;
  strcpy(m.messages[0].name, "Alice");
  m.messages[0].age_s = 125;
  strcpy(m.messages[1].name, "Base camp");
  m.messages[1].age_s = 3700;
  m.repeater_count = 3;
  setRepeater(m.repeaters[0], 0xA3, 4, DASH_TX_KNOWN, 3, 5);
  setRepeater(m.repeaters[1], 0x7F, 3, DASH_TX_KNOWN, 2, 40);
  setRepeater(m.repeaters[2], 0x0C, 1, DASH_TX_KNOWN, 1, 130);
  m.gps = DASH_GPS_FIX;
  m.satellites = 9;
  m.moving = true;
  m.speed = 12;
  strcpy(m.speed_unit, "mph");
  strcpy(m.heading, "NW");
  m.bluetooth = DASH_BT_CONNECTED;
  m.weather_available = true;
  strcpy(m.weather[0], "72F Cloudy");
  strcpy(m.weather[1], "Wind SE 8");
  strcpy(m.weather[2], "H 81 L 63");
  return m;
}

static DashModel emptyModel() {
  DashModel m = {};
  m.batt_percent = 8;
  m.muted = true;
  m.bluetooth = DASH_BT_WAITING;
  m.bt_pin = 4821;   // must show as 004821
  strcpy(m.node_name, "Digitaino");
  strcpy(m.date, "Tue Dec 23");
  return m;
}

static DashModel worstModel() {
  DashModel m = typicalModel();
  m.hour = 23;
  m.minute = 59;
  m.batt_percent = 100;
  m.muted = true;
  m.unread = 1234;
  strcpy(m.messages[0].name, "WWWWWWWWWW");
  m.messages[0].age_s = 45 * 86400;
  strcpy(m.messages[1].name, "gjpqygjpqy");   // descenders
  m.messages[1].age_s = 4000000000u;
  m.repeater_count = 4;
  setRepeater(m.repeaters[0], 0xDB, 4, DASH_TX_KNOWN, 4, 59);
  setRepeater(m.repeaters[1], 0xEE, 4, DASH_TX_PENDING, 0, 59 * 60);
  setRepeater(m.repeaters[2], 0xB8, 2, DASH_TX_FAILED, 0, 23 * 3600);
  setRepeater(m.repeaters[3], 0x00, -1, DASH_TX_KNOWN, 4, 99 * 86400);
  m.satellites = 255;
  m.speed = 120;
  strcpy(m.heading, "NNW");
  m.bluetooth = DASH_BT_WAITING;
  m.bt_pin = 888888;
  strcpy(m.weather[0], "-104F Snow");
  strcpy(m.weather[1], "COASTAL FL");
  m.alert = true;
  strcpy(m.alert_text, "STAGNATIO");   // the longest that fits
  return m;
}

// The dividers belong to no panel, so they are solid whatever is focused, and
// unfocused content keeps a dark column on both sides of the vertical one.
static void checkDividers(const FramebufferDisplay& d, DashPanel focus) {
  for (int y = 0; y < 64; y++) EXPECT_TRUE(d.lit(63, y)) << "vertical divider, y=" << y;
  for (int x = 0; x < 128; x++) EXPECT_TRUE(d.lit(x, 38)) << "horizontal divider, x=" << x;
  for (int x = 0; x < 63; x++) EXPECT_TRUE(d.lit(x, 12)) << "strip line, x=" << x;

  for (int y = 0; y < 64; y++) {
    if (y == 12 || y == 38) continue;
    bool left_inverted = (focus == DASH_MESSAGES && y >= 13 && y < 38) || (focus == DASH_POSITION && y >= 39);
    EXPECT_EQ(left_inverted, d.lit(62, y)) << "left margin, y=" << y;
  }
  for (int y = 0; y < 64; y++) {
    if (y == 38) continue;
    bool right_inverted = (focus == DASH_SIGNALS && y < 38) || (focus == DASH_WEATHER && y >= 39);
    EXPECT_EQ(right_inverted, d.lit(64, y)) << "right margin, y=" << y;
  }
  // Text never touches the line above it
  for (int x = 0; x < 63; x++) {
    EXPECT_FALSE(d.lit(x, 11)) << "below battery, x=" << x;
    EXPECT_EQ(focus == DASH_MESSAGES, d.lit(x, 13)) << "above messages, x=" << x;
    EXPECT_EQ(focus == DASH_POSITION, d.lit(x, 39)) << "above position, x=" << x;
  }
  for (int x = 64; x < 128; x++) EXPECT_EQ(focus == DASH_WEATHER, d.lit(x, 39)) << "above weather, x=" << x;
}

static const char* PANEL_NAMES[4] = { "messages", "signals", "position", "weather" };

TEST(Dashboard, TypicalInEveryFocus) {
  for (int f = 0; f < 4; f++) {
    FramebufferDisplay d;
    renderDashboard(d, typicalModel(), (DashPanel)f);
    snapshot(d, (std::string("dashboard-typical-focus-") + PANEL_NAMES[f]).c_str());
    checkDividers(d, (DashPanel)f);
  }
}

TEST(Dashboard, Empty) {
  FramebufferDisplay d;
  renderDashboard(d, emptyModel(), DASH_MESSAGES);
  snapshot(d, "dashboard-empty");
}

TEST(Dashboard, WaitingForBluetoothWithoutPin) {
  DashModel no_pin = emptyModel(), pin = emptyModel();
  no_pin.bt_pin = 0;
  FramebufferDisplay a, b;
  renderDashboard(a, no_pin, DASH_MESSAGES);
  renderDashboard(b, pin, DASH_MESSAGES);
  snapshot(a, "dashboard-bt-wait-no-pin");
  EXPECT_FALSE(a.same(b));
}

TEST(Dashboard, WorstCaseWidthsAndAlertBlink) {
  DashModel m = worstModel();
  FramebufferDisplay on, off;
  m.now_ms = 10499;
  renderDashboard(on, m, DASH_SIGNALS);
  snapshot(on, "dashboard-worst-alert-on");
  m.now_ms = 10500;
  renderDashboard(off, m, DASH_SIGNALS);
  snapshot(off, "dashboard-worst-alert-off");
  EXPECT_FALSE(on.same(off));
}

TEST(Dashboard, AlertKindStaysVisibleWhileTheMarkBlinks) {
  DashModel m = typicalModel();
  strcpy(m.weather[1], "TORNADO");
  strcpy(m.alert_text, "WATCH");
  m.alert = true;
  FramebufferDisplay on, off;
  m.now_ms = 0;
  renderDashboard(on, m, DASH_MESSAGES);
  snapshot(on, "dashboard-alert-watch");
  m.now_ms = 500;
  renderDashboard(off, m, DASH_MESSAGES);
  bool mark_differs = false;
  for (int y = 0; y < 64; y++)
    for (int x = 0; x < 128; x++) {
      if (x >= 67 && x < 73 && y >= 56) mark_differs |= on.lit(x, y) != off.lit(x, y);
      else ASSERT_EQ(on.lit(x, y), off.lit(x, y)) << x << "," << y;
    }
  EXPECT_TRUE(mark_differs);
}

TEST(Dashboard, UnknownMessageAgeLeavesTheLineToTheName) {
  DashModel m = typicalModel(), cut = m;
  strcpy(m.messages[0].name, "Expedition");   // 10 characters
  m.messages[0].age_s = DASH_AGE_UNKNOWN;
  strcpy(cut.messages[0].name, "Expeditio");
  cut.messages[0].age_s = DASH_AGE_UNKNOWN;
  FramebufferDisplay a, b;
  renderDashboard(a, m, DASH_SIGNALS);
  snapshot(a, "dashboard-message-age-unknown");
  renderDashboard(b, cut, DASH_SIGNALS);
  EXPECT_FALSE(a.same(b)) << "the 10th character must show";
}

TEST(Dashboard, NothingEscapesItsPanelInAnyState) {
  DashModel models[] = { typicalModel(), emptyModel(), worstModel(), worstModel() };
  strcpy(models[3].speed_unit, "km/h");
  models[3].speed = 65535;
  for (const DashModel& m : models) {
    for (int f = 0; f < 4; f++) {
      FramebufferDisplay d;
      renderDashboard(d, m, (DashPanel)f);
      EXPECT_EQ(0, d.oob_writes);
      checkDividers(d, (DashPanel)f);
    }
  }
}

// Inverting a panel must not change what it shows
TEST(Dashboard, FocusedPanelIsExactInverse) {
  const int rects[4][4] = { { 0, 13, 63, 25 }, { 64, 0, 64, 38 }, { 0, 39, 63, 25 }, { 64, 39, 64, 25 } };
  for (int f = 0; f < 4; f++) {
    FramebufferDisplay a, b;
    renderDashboard(a, worstModel(), (DashPanel)f);
    renderDashboard(b, worstModel(), (DashPanel)((f + 1) & 3));
    const int* r = rects[f];
    for (int y = r[1]; y < r[1] + r[3]; y++)
      for (int x = r[0]; x < r[0] + r[2]; x++) ASSERT_NE(a.lit(x, y), b.lit(x, y)) << f << ": " << x << "," << y;
  }
}

TEST(Dashboard, MoveFocusWithoutWrapping) {
  EXPECT_EQ(DASH_SIGNALS, dashMoveFocus(DASH_MESSAGES, K_RIGHT));
  EXPECT_EQ(DASH_POSITION, dashMoveFocus(DASH_MESSAGES, K_DOWN));
  EXPECT_EQ(DASH_MESSAGES, dashMoveFocus(DASH_MESSAGES, K_LEFT));
  EXPECT_EQ(DASH_MESSAGES, dashMoveFocus(DASH_MESSAGES, K_UP));
  EXPECT_EQ(DASH_POSITION, dashMoveFocus(DASH_WEATHER, K_LEFT));
  EXPECT_EQ(DASH_SIGNALS, dashMoveFocus(DASH_WEATHER, K_UP));
  EXPECT_EQ(DASH_WEATHER, dashMoveFocus(DASH_WEATHER, K_RIGHT));
  EXPECT_EQ(DASH_WEATHER, dashMoveFocus(DASH_WEATHER, K_DOWN));
  EXPECT_EQ(DASH_SIGNALS, dashMoveFocus(DASH_SIGNALS, K_ENTER));
}

TEST(Dashboard, RefreshesFasterOnlyWhileAnAlertBlinks) {
  DashModel m = typicalModel();
  EXPECT_EQ(1000, dashRefreshMs(m));
  m.alert = true;
  EXPECT_EQ(500, dashRefreshMs(m));
  m.weather_available = false;
  EXPECT_EQ(1000, dashRefreshMs(m));
}

// ---- Menu ----

static const MenuContext CTX = { 3, false, true, true };

static MenuResult press(MenuState& s, char key, const MenuContext& ctx, int times = 1) {
  MenuResult r = { MenuResult::NONE, ACT_NONE };
  while (times-- > 0) r = menuKey(s, key, ctx);
  return r;
}

static void menuSnapshot(const MenuState& s, const MenuContext& ctx, const char* name) {
  FramebufferDisplay d;
  renderMenu(d, s, ctx);
  snapshot(d, name);
  for (int y = 0; y < 14; y++)
    for (int x = 0; x < 128; x++) ASSERT_FALSE(d.lit(x, y)) << "the status bar belongs to the caller";
}

TEST(Menu, Snapshots) {
  MenuState s;
  menuInit(s, MENU_MAIN, CTX);
  menuSnapshot(s, CTX, "menu-main-top");
  press(s, K_DOWN, CTX, 6);
  menuSnapshot(s, CTX, "menu-main-last-row");

  menuInit(s, MENU_MAIN, CTX);
  press(s, K_DOWN, CTX);
  press(s, K_ENTER, CTX);
  menuSnapshot(s, CTX, "menu-mesh-nodes");

  MenuContext quick = { 0, true, true, true };
  menuInit(s, MENU_QUICK_ACTIONS, quick);
  menuSnapshot(s, quick, "menu-quick-actions-muted-gps-on");

  MenuContext no_weather = { 1234, false, false, false };
  menuInit(s, MENU_MAIN, no_weather);
  menuSnapshot(s, no_weather, "menu-main-no-weather");
}

TEST(Menu, RootHeaderShowsCallersTextAndSubmenusTheirPosition) {
  MenuContext dated = CTX;
  dated.root_right = "Tue 23 Dec";
  MenuState s;
  menuInit(s, MENU_MAIN, dated);
  menuSnapshot(s, dated, "menu-main-date");
  FramebufferDisplay with, without;
  renderMenu(with, s, dated);
  renderMenu(without, s, CTX);
  EXPECT_FALSE(with.same(without));

  press(s, K_ENTER, dated);
  FramebufferDisplay sub_with, sub_without;
  renderMenu(sub_with, s, dated);
  renderMenu(sub_without, s, CTX);
  EXPECT_TRUE(sub_with.same(sub_without));
}

TEST(Menu, SubmenuStartsAtTopAndBackRestoresParent) {
  MenuState s;
  menuInit(s, MENU_MAIN, CTX);
  press(s, K_DOWN, CTX, 4);   // Radio, scrolled
  uint8_t top = s.list[0].top;
  EXPECT_EQ(1, top);

  EXPECT_EQ(MenuResult::NONE, press(s, K_ENTER, CTX).kind);
  EXPECT_EQ(1, s.depth);
  EXPECT_EQ(0, s.list[1].sel);
  press(s, K_DOWN, CTX);
  MenuResult r = press(s, K_ENTER, CTX);
  EXPECT_EQ(MenuResult::ACTION, r.kind);
  EXPECT_EQ(ACT_PACKETS, r.action);

  EXPECT_EQ(MenuResult::NONE, press(s, K_BACK, CTX).kind);
  EXPECT_EQ(0, s.depth);
  EXPECT_EQ(4, s.list[0].sel);
  EXPECT_EQ(top, s.list[0].top);

  press(s, K_ENTER, CTX);     // entering again starts at the first row again
  EXPECT_EQ(0, s.list[1].sel);
  press(s, K_BACK, CTX);
  r = press(s, K_BACK, CTX);
  EXPECT_EQ(MenuResult::EXIT, r.kind);
  EXPECT_EQ(ACT_NONE, r.action);
}

TEST(Menu, LeftAndRightDoNothing) {
  MenuState s;
  menuInit(s, MENU_MAIN, CTX);
  EXPECT_EQ(MenuResult::NONE, press(s, K_LEFT, CTX).kind);
  EXPECT_EQ(MenuResult::NONE, press(s, K_RIGHT, CTX).kind);
  EXPECT_EQ(0, s.depth);
  EXPECT_EQ(0, s.list[0].sel);
}

// Every action in the order it appears, submenus expanded
static std::vector<int> walk(MenuRoot root, const MenuContext& ctx) {
  std::vector<int> out;
  MenuState s;
  menuInit(s, root, ctx);
  for (int i = 0; i < s.list[0].count; i++) {
    MenuResult r = press(s, K_ENTER, ctx);
    if (r.kind == MenuResult::ACTION) {
      out.push_back(r.action);
    } else {
      for (int j = 0; j < s.list[1].count; j++) {
        out.push_back(press(s, K_ENTER, ctx).action);
        press(s, K_DOWN, ctx);
      }
      press(s, K_BACK, ctx);
    }
    press(s, K_DOWN, ctx);
  }
  return out;
}

TEST(Menu, EveryRowReturnsItsAction) {
  std::vector<int> main = { ACT_MESSAGES, ACT_QUICK_MSG, ACT_CONTACTS, ACT_SIGNALS, ACT_NEARBY, ACT_RECENT, ACT_ADVERT,
                            ACT_WEATHER, ACT_GPS, ACT_NAV, ACT_RADIO, ACT_PACKETS, ACT_SETTINGS, ACT_POWER_OFF };
  EXPECT_EQ(main, walk(MENU_MAIN, CTX));

  std::vector<int> quick = { ACT_TOGGLE_MUTE, ACT_TOGGLE_GPS, ACT_PROBE, ACT_ADVERT, ACT_POWER_OFF };
  EXPECT_EQ(quick, walk(MENU_QUICK_ACTIONS, CTX));
}

TEST(Menu, HiddenRowsAreSkipped) {
  MenuContext ctx = CTX;
  ctx.weather_available = false;
  std::vector<int> expected = { ACT_MESSAGES, ACT_QUICK_MSG, ACT_CONTACTS, ACT_SIGNALS, ACT_NEARBY, ACT_RECENT, ACT_ADVERT,
                                ACT_GPS, ACT_NAV, ACT_RADIO, ACT_PACKETS, ACT_SETTINGS, ACT_POWER_OFF };
  EXPECT_EQ(expected, walk(MENU_MAIN, ctx));
}

TEST(Menu, SelectionStaysValidWhenARowDisappears) {
  MenuState s;
  menuInit(s, MENU_MAIN, CTX);
  press(s, K_DOWN, CTX, 6);
  MenuContext ctx = CTX;
  ctx.weather_available = false;
  FramebufferDisplay d;
  renderMenu(d, s, ctx);
  EXPECT_EQ(0, d.oob_writes);
  EXPECT_EQ(ACT_POWER_OFF, press(s, K_ENTER, ctx).action);
}

// ---- UIKit ----

TEST(UIKit, ConfirmSnapshots) {
  MenuState s;
  menuInit(s, MENU_MAIN, CTX);
  for (int yes = 0; yes < 2; yes++) {
    FramebufferDisplay d;
    renderMenu(d, s, CTX);
    ConfirmState c = { "Power off?", yes == 1 };
    drawConfirm(d, c);
    snapshot(d, yes ? "confirm-yes" : "confirm-no");
  }
}

TEST(UIKit, LongTextStaysOnScreen) {
  const char* text = "A very long text that can never fit on one line";
  FramebufferDisplay d;
  drawHeader(d, text, text);
  for (int r = 0; r < LIST_ROWS; r++) drawListRow(d, r, true, text, r & 1 ? text : "12");
  snapshot(d, "uikit-long-text");
  ConfirmState c = { text, false };
  drawConfirm(d, c);
  snapshot(d, "confirm-long-question");
}

TEST(UIKit, ConfirmKeys) {
  ConfirmState c = { "Sure?", false };
  EXPECT_EQ(CONFIRM_NO, confirmKey(c, K_ENTER));
  for (char k : { K_UP, K_DOWN, K_LEFT, K_RIGHT }) {
    bool before = c.yes_selected;
    EXPECT_EQ(CONFIRM_NONE, confirmKey(c, k));
    EXPECT_NE(before, c.yes_selected);
  }
  c.yes_selected = true;
  EXPECT_EQ(CONFIRM_NONE, confirmKey(c, 'x'));
  EXPECT_EQ(CONFIRM_YES, confirmKey(c, K_ENTER));
  EXPECT_EQ(CONFIRM_NO, confirmKey(c, K_BACK));
}

TEST(UIKit, ListKeyDoesNotWrapAndWindowFollows) {
  ListState s = { 6, 0, 0 };
  EXPECT_TRUE(listKey(s, K_UP, 4));
  EXPECT_EQ(0, s.sel);
  const int tops[] = { 0, 0, 0, 1, 2, 2 };
  for (int i = 0; i < 6; i++) {
    EXPECT_TRUE(listKey(s, K_DOWN, 4));
    EXPECT_EQ(i < 5 ? i + 1 : 5, s.sel);
    EXPECT_EQ(tops[i], s.top);
  }
  const int up_tops[] = { 2, 2, 2, 1, 0 };
  for (int i = 0; i < 5; i++) {
    listKey(s, K_UP, 4);
    EXPECT_EQ(4 - i, s.sel);
    EXPECT_EQ(up_tops[i], s.top);
  }
  EXPECT_FALSE(listKey(s, K_LEFT, 4));
  EXPECT_FALSE(listKey(s, K_ENTER, 4));

  ListState empty = { 0, 0, 0 };
  EXPECT_TRUE(listKey(empty, K_DOWN, 4));
  EXPECT_EQ(0, empty.sel);
}

TEST(UIKit, EverySignalLevelLooksDifferent) {
  for (int H : { 7, 8, 10 }) {
    FramebufferDisplay level[5];
    for (int b = 0; b <= 4; b++) drawSignalBars(level[b], 0, 0, b, false, H);
    for (int b = 1; b <= 4; b++) EXPECT_FALSE(level[b].same(level[b - 1])) << "H=" << H << " bars=" << b;
    FramebufferDisplay unknown;
    drawSignalBars(unknown, 0, 0, -1, false, H);
    EXPECT_TRUE(unknown.same(level[0]));
  }
}

TEST(UIKit, ListClamp) {
  ListState s = { 10, 9, 6 };
  listClamp(s, 5, 4);
  EXPECT_EQ(5, s.count);
  EXPECT_EQ(4, s.sel);
  EXPECT_EQ(1, s.top);
  listClamp(s, 2, 4);
  EXPECT_EQ(1, s.sel);
  EXPECT_EQ(0, s.top);
  listClamp(s, 0, 4);
  EXPECT_EQ(0, s.sel);
  EXPECT_EQ(0, s.top);
}

TEST(UIKit, FormatAge) {
  const struct { uint32_t s; const char* out; } cases[] = {
    { 0, "0s" }, { 5, "5s" }, { 40, "40s" }, { 59, "59s" }, { 60, "1m" }, { 125, "2m" }, { 3599, "59m" },
    { 3600, "1h" }, { 10800, "3h" }, { 86399, "23h" }, { 86400, "1d" }, { 172800, "2d" },
    { 99 * 86400, "99d" }, { 100 * 86400, "99d" }, { 0xFFFFFFFF, "99d" },
  };
  for (auto& c : cases) {
    char buf[4];
    formatAge(buf, sizeof(buf), c.s);
    EXPECT_STREQ(c.out, buf);
  }
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
