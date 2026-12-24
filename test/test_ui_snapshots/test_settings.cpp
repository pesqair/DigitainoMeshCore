// The Settings section: groups, rows, pickers and editors. main() is in test_ui_snapshots.cpp.

#include <math.h>
#include <random>
#include <set>
#include <string>
#include <vector>
#include "SettingsView.h"
#include "Snapshot.h"

using namespace uikit;

static SettingsModel usual() {
  SettingsModel m = {};
  m.timeout_s = 15;
  m.ui.bar_signal = true;
  m.has_buzzer = true;
  m.tx_dbm = m.tx_max = 22;
  m.ui.auto_ping = true;
  m.freq_mhz = 910.525f;
  m.bw_khz = 62.5f;
  m.sf = 7;
  m.cr = 5;
  m.gps = SET_GPS_ON;
  m.has_bluetooth = m.bluetooth = true;
  m.pin = 48213;
  m.pin_random = true;
  m.name = "Digitaino";
  m.version = "v1.19.0-abc1234";
  m.build_date = "23-Dec-2026";
  m.battery_mv = 4021;
  return m;
}

static SettingsModel widest() {
  SettingsModel m = usual();
  m.timeout_s = UINT32_MAX;
  m.tz_hours = -11.5f;
  m.tx_dbm = -9;
  m.ui.motion = MOTION_DRIVE;
  m.freq_mhz = 2499.999f;
  m.bw_khz = 31.25f;
  m.sf = 12;
  m.cr = 8;
  m.gps = SET_GPS_MISSING;
  m.gps_period_s = 0;
  m.name = "A node with a very long name 31";
  m.version = "v10.20.30-rc1";
  m.pin = 999999;
  return m;
}

static SettingsState root() {
  SettingsState s;
  settingsOpen(s);
  return s;
}

static SettingsState groupAt(SettingsGroup g, uint8_t row = 0) {
  SettingsState s = root();
  s.view = SETTINGS_GROUP;
  s.group = g;
  s.rows.sel = row;
  return s;
}

static uint8_t rowOf(Setting wanted, const SettingsModel& m, SettingsGroup& group) {
  Setting rows[SETTINGS_COUNT];
  for (uint8_t g = 0; g < SETTINGS_GROUPS; g++) {
    uint8_t n = groupSettings((SettingsGroup)g, m, rows);
    for (uint8_t i = 0; i < n; i++) {
      if (rows[i] == wanted) {
        group = (SettingsGroup)g;
        return i;
      }
    }
  }
  ADD_FAILURE() << "setting " << (int)wanted << " is not shown";
  return 0;
}

// On the row of that setting
static SettingsState at(Setting setting, const SettingsModel& m) {
  SettingsGroup g = GROUP_DISPLAY;
  uint8_t row = rowOf(setting, m, g);
  return groupAt(g, row);
}

static void none(SettingsState& s, const SettingsModel& m, const std::string& keys) {
  for (char k : keys) EXPECT_EQ(SettingsResult::NONE, settingsKey(s, m, k).kind);
}

static void isSet(Setting setting, int32_t value, SettingsResult r) {
  EXPECT_EQ(SettingsResult::SET, r.kind);
  EXPECT_EQ(setting, r.setting);
  EXPECT_EQ(value, r.value);
}

static std::string value(Setting setting, const SettingsModel& m) {
  char buf[33];
  settingValue(buf, sizeof(buf), setting, m);
  return buf;
}

static void scene(const std::string& name, const SettingsState& s, const SettingsModel& m) {
  FramebufferDisplay d;
  renderSettings(d, s, m);
  snapshot(d, name.c_str());
  for (int y = 0; y < 14; y++)
    for (int x = 0; x < 128; x++) ASSERT_FALSE(d.lit(x, y)) << name << ": the status bar belongs to the caller";
}

static const std::string ENTER(1, K_ENTER), DOWN(1, K_DOWN), UP(1, K_UP), BACK(1, K_BACK);

// ---- Snapshots ----

TEST(Settings, RootSnapshots) {
  SettingsModel m = usual();
  scene("settings", root(), m);
  SettingsState s = root();
  none(s, m, DOWN + DOWN + DOWN + DOWN + DOWN);
  scene("settings-bottom", s, m);
  m.muted = true;
  m.bluetooth = false;
  m.gps = SET_GPS_OFF;
  m.tx_dbm = -9;
  scene("settings-muted-off", root(), m);
  m.gps = SET_GPS_UNSUPPORTED;
  m.has_bluetooth = m.has_buzzer = false;
  scene("settings-fewest", root(), m);
}

TEST(Settings, GroupSnapshots) {
  static const char* const names[] = { "display", "sound", "radio", "gps", "bluetooth", "system" };
  const SettingsModel models[] = { usual(), widest() };
  for (int k = 0; k < 2; k++) {
    for (uint8_t g = 0; g < SETTINGS_GROUPS; g++) {
      Setting rows[SETTINGS_COUNT];
      uint8_t n = groupSettings((SettingsGroup)g, models[k], rows);
      std::string name = std::string("settings-") + names[g] + (k ? "-widest" : "");
      scene(name, groupAt((SettingsGroup)g), models[k]);
      if (n > LIST_ROWS) scene(name + "-bottom", groupAt((SettingsGroup)g, n - 1), models[k]);
    }
  }
}

TEST(Settings, PickerSnapshots) {
  SettingsModel m = usual();
  for (auto& c : { std::make_pair(SETTING_TIMEOUT, "timeout"), std::make_pair(SETTING_MOTION, "motion"), std::make_pair(SETTING_GPS_PERIOD, "gps-period") }) {
    SettingsState s = at(c.first, m);
    none(s, m, ENTER);
    scene(std::string("settings-pick-") + c.second, s, m);
    none(s, m, DOWN + DOWN + DOWN + DOWN + DOWN + DOWN);
    scene(std::string("settings-pick-") + c.second + "-bottom", s, m);
  }
  m.timeout_s = 45;
  SettingsState s = at(SETTING_TIMEOUT, m);
  scene("settings-display-other-timeout", s, m);
  none(s, m, ENTER);
  scene("settings-pick-timeout-other", s, m);
}

TEST(Settings, EditorSnapshots) {
  SettingsModel m = usual();
  const struct { Setting setting; int value; const char* name; } cases[] = {
    { SETTING_TX_POWER, 22, "tx-max" }, { SETTING_TX_POWER, -9, "tx-min" }, { SETTING_TX_POWER, 10, "tx" },
    { SETTING_TIME_ZONE, TIME_ZONE_MAX, "tz-max" }, { SETTING_TIME_ZONE, TIME_ZONE_MIN, "tz-min" },
    { SETTING_TIME_ZONE, 330, "tz-half" }, { SETTING_TIME_ZONE, -690, "tz-widest" } };
  for (auto& c : cases) {
    m.tx_dbm = c.value;
    m.tz_hours = c.value / 60.0f;
    SettingsState s = at(c.setting, m);
    none(s, m, ENTER);
    EXPECT_EQ(SETTINGS_EDIT, s.view);
    scene(std::string("settings-edit-") + c.name, s, m);
  }
}

TEST(Settings, RebootSnapshot) {
  SettingsModel m = usual();
  SettingsState s = at(SETTING_REBOOT, m);
  none(s, m, ENTER);
  scene("settings-reboot", s, m);
}

// Labels and values are complete and apart, whatever the values are. Only a long name is cut.
TEST(Settings, EveryRowFits) {
  SettingsModel models[] = { usual(), widest(), widest(), widest() };
  models[0].timeout_s = 0;
  models[2].timeout_s = 99999;
  models[2].tz_hours = 5.5f;
  models[2].tx_dbm = 22;
  models[2].gps_period_s = UINT32_MAX;
  models[3].gps_period_s = 99999;
  struct Text : FramebufferDisplay {
    std::vector<std::string> printed;
    void print(const char* s) override {
      printed.push_back(s);
      FramebufferDisplay::print(s);
    }
  };
  for (auto& m : models) {
    m.name = "Short";
    for (uint8_t i = 0; i < SETTINGS_COUNT; i++) {
      Text d;
      renderSettings(d, at((Setting)i, m), m);
      EXPECT_EQ(0, d.oob_writes);
      std::string v = value((Setting)i, m);
      bool found = v.empty();
      for (auto& t : d.printed) {
        found |= t == v;
        EXPECT_EQ(std::string::npos, t.find("...")) << t;
      }
      EXPECT_TRUE(found) << i << " " << v;
    }
  }
}

// ---- Moving around ----

TEST(Settings, GroupsAndBack) {
  SettingsModel m = usual();
  SettingsState s = root();
  none(s, m, DOWN + DOWN + ENTER);
  EXPECT_EQ(SETTINGS_GROUP, s.view);
  EXPECT_EQ(GROUP_RADIO, s.group);
  none(s, m, DOWN + BACK);
  EXPECT_EQ(SETTINGS_ROOT, s.view);
  EXPECT_EQ(2, s.root.sel);
  none(s, m, ENTER);
  EXPECT_EQ(0, s.rows.sel);
  none(s, m, BACK);
  EXPECT_EQ(SettingsResult::EXIT, settingsKey(s, m, K_BACK).kind);
}

TEST(Settings, OpenedOnAGroupBackLeaves) {
  SettingsModel m = usual();
  SettingsState s;
  settingsOpenGroup(s, GROUP_RADIO);
  none(s, m, ENTER + BACK);   // through the editor
  EXPECT_EQ(SETTINGS_GROUP, s.view);
  EXPECT_EQ(SettingsResult::EXIT, settingsKey(s, m, K_BACK).kind);
}

TEST(Settings, HiddenGroupsAreSkipped) {
  SettingsModel m = usual();
  m.gps = SET_GPS_UNSUPPORTED;
  m.has_bluetooth = false;
  SettingsState s = root();
  none(s, m, DOWN + DOWN + DOWN + DOWN + DOWN + ENTER);
  EXPECT_EQ(GROUP_SYSTEM, s.group);
  Setting rows[SETTINGS_COUNT];
  EXPECT_EQ(0, groupSettings(GROUP_GPS, m, rows));
  EXPECT_EQ(0, groupSettings(GROUP_BLUETOOTH, m, rows));
  EXPECT_EQ(4, groupSettings(GROUP_DISPLAY, m, rows));   // no speed
  EXPECT_EQ(6, groupSettings(GROUP_RADIO, m, rows));     // no motion mode
}

TEST(Settings, OnlyEnterActs) {
  SettingsModel m = usual();
  for (uint8_t i = 0; i < SETTINGS_COUNT; i++) {
    SettingsState s = at((Setting)i, m);
    for (uint8_t k : { KEY_LEFT, KEY_RIGHT, KEY_NEXT, KEY_PREV, KEY_SELECT }) {
      EXPECT_EQ(SettingsResult::NONE, settingsKey(s, m, (char)k).kind);
      EXPECT_EQ(SETTINGS_GROUP, s.view);
    }
  }
}

// ---- Toggles and information ----

TEST(Settings, TogglesReturnTheOtherValue) {
  SettingsModel m = usual();
  struct { Setting setting; bool& field; } cases[] = {
    { SETTING_BAR_VOLTAGE, m.ui.bar_voltage }, { SETTING_BAR_SIGNAL, m.ui.bar_signal }, { SETTING_BAR_SPEED, m.ui.bar_speed },
    { SETTING_MUTE, m.muted }, { SETTING_BEEP_WITH_APP, m.ui.beep_with_app }, { SETTING_AUTO_PING, m.ui.auto_ping },
    { SETTING_ADVERT_POSITION, m.advert_position }, { SETTING_BLUETOOTH, m.bluetooth } };
  for (auto& c : cases) {
    for (bool on : { false, true }) {
      c.field = on;
      SettingsState s = at(c.setting, m);
      EXPECT_EQ(on ? "On" : "Off", value(c.setting, m));
      isSet(c.setting, !on, settingsKey(s, m, K_ENTER));
      EXPECT_EQ(SETTINGS_GROUP, s.view);
    }
  }
}

// ---- NodePrefs::ui_flags ----

TEST(UiFlags, EachBit) {
  UiFlags v = readUiFlags(0);   // the default
  EXPECT_FALSE(v.bar_voltage || v.bar_signal || v.bar_speed || v.beep_with_app);
  EXPECT_TRUE(v.auto_ping);
  EXPECT_EQ(MOTION_OFF, v.motion);
  EXPECT_TRUE(readUiFlags(0x01).bar_voltage);
  EXPECT_TRUE(readUiFlags(0x02).bar_signal);
  EXPECT_TRUE(readUiFlags(0x04).bar_speed);
  EXPECT_TRUE(readUiFlags(0x08).beep_with_app);
  EXPECT_FALSE(readUiFlags(0x10).auto_ping);
  EXPECT_EQ(MOTION_AUTO, readUiFlags(0x20).motion);
  EXPECT_EQ(MOTION_BIKE, readUiFlags(0x40).motion);
  EXPECT_EQ(MOTION_DRIVE, readUiFlags(0x60).motion);
}

TEST(UiFlags, NothingElseChanges) {
  const struct { Setting setting; int32_t value; uint8_t mask, bits; } cases[] = {
    { SETTING_BAR_VOLTAGE, 1, 0x01, 0x01 }, { SETTING_BAR_VOLTAGE, 0, 0x01, 0 }, { SETTING_BAR_SIGNAL, 1, 0x02, 0x02 },
    { SETTING_BAR_SIGNAL, 0, 0x02, 0 }, { SETTING_BAR_SPEED, 1, 0x04, 0x04 }, { SETTING_BAR_SPEED, 0, 0x04, 0 },
    { SETTING_BEEP_WITH_APP, 1, 0x08, 0x08 }, { SETTING_BEEP_WITH_APP, 0, 0x08, 0 },
    { SETTING_AUTO_PING, 1, 0x10, 0 }, { SETTING_AUTO_PING, 0, 0x10, 0x10 },   // inverted
    { SETTING_MOTION, MOTION_OFF, 0x60, 0 }, { SETTING_MOTION, MOTION_AUTO, 0x60, 0x20 },
    { SETTING_MOTION, MOTION_BIKE, 0x60, 0x40 }, { SETTING_MOTION, MOTION_DRIVE, 0x60, 0x60 },
    { SETTING_TX_POWER, 10, 0, 0 }, { SETTING_MUTE, 1, 0, 0 } };
  for (int f = 0; f < 256; f++) {   // with bit 7, which has no meaning
    EXPECT_EQ(f, writeUiFlags(f, readUiFlags(f)));
    for (auto& c : cases) EXPECT_EQ((f & ~c.mask) | c.bits, uiFlagsWith(f, c.setting, c.value)) << f << " " << (int)c.setting;
  }
}

TEST(Settings, Gps) {
  SettingsModel m = usual();
  SettingsState s = at(SETTING_GPS, m);
  isSet(SETTING_GPS, 0, settingsKey(s, m, K_ENTER));
  m.gps = SET_GPS_OFF;
  isSet(SETTING_GPS, 1, settingsKey(s, m, K_ENTER));
  m.gps = SET_GPS_MISSING;
  EXPECT_EQ("None", value(SETTING_GPS, m));
  EXPECT_EQ(SettingsResult::INFO, settingsKey(s, m, K_ENTER).kind);
  EXPECT_STREQ("No GPS found", settingInfo(SETTING_GPS, m));
  s = at(SETTING_GPS_PERIOD, m);   // no list to pick from either
  EXPECT_EQ(SettingsResult::INFO, settingsKey(s, m, K_ENTER).kind);
  EXPECT_EQ(SETTINGS_GROUP, s.view);
  EXPECT_STREQ("No GPS found", settingInfo(SETTING_GPS_PERIOD, m));
}

TEST(Settings, WhereThePinComesFrom) {
  const struct { uint32_t in_use, saved, at_start; bool random; const char* info; } cases[] = {
    { 482133, 0, 0, true, "New at every start" }, { 123456, 0, 0, false, "Set by the firmware" },
    { 111111, 111111, 111111, true, "Set in the app" },
    { 482133, 222222, 0, true, "New PIN at restart" },        // set since the start
    { 111111, 222222, 111111, true, "New PIN at restart" },   // changed
    { 111111, 0, 111111, true, "New PIN at restart" } };      // cleared
  for (auto& c : cases) {
    SettingsModel m = usual();
    m.pin = c.in_use;
    m.pin_saved = c.saved;
    m.pin_saved_at_start = c.at_start;
    m.pin_random = c.random;
    EXPECT_STREQ(c.info, settingInfo(SETTING_PIN, m));
    char shown[8];
    snprintf(shown, sizeof(shown), "%06u", (unsigned)c.in_use);
    EXPECT_EQ(shown, value(SETTING_PIN, m));
  }
}

TEST(Settings, InformationSaysWhereItIsSet) {
  SettingsModel m = usual();
  for (Setting i : { SETTING_FREQUENCY, SETTING_SPREADING, SETTING_BANDWIDTH, SETTING_CODING, SETTING_PIN, SETTING_NAME,
                     SETTING_VERSION, SETTING_BUILT, SETTING_BATTERY }) {
    SettingsState s = at(i, m);
    SettingsResult r = settingsKey(s, m, K_ENTER);
    EXPECT_EQ(SettingsResult::INFO, r.kind);
    EXPECT_EQ(i, r.setting);
    EXPECT_LE(strlen(settingInfo(i, m)), 20u);
  }
  EXPECT_STREQ("Set in the app", settingInfo(SETTING_FREQUENCY, m));
  EXPECT_STREQ("New at every start", settingInfo(SETTING_PIN, m));
  EXPECT_STREQ("v1.19.0-abc1234", settingInfo(SETTING_VERSION, m));
  EXPECT_EQ("v1.19.0", value(SETTING_VERSION, m));
  EXPECT_EQ("910.525", value(SETTING_FREQUENCY, m));
  EXPECT_EQ("62.5 kHz", value(SETTING_BANDWIDTH, m));
  EXPECT_EQ("4/5", value(SETTING_CODING, m));
  EXPECT_EQ("048213", value(SETTING_PIN, m));
  EXPECT_EQ("4.02 V", value(SETTING_BATTERY, m));
  m.pin = 0;
  Setting rows[SETTINGS_COUNT];
  EXPECT_EQ(1, groupSettings(GROUP_BLUETOOTH, m, rows));
}

TEST(Settings, RebootAsksFirst) {
  SettingsModel m = usual();
  SettingsState s = at(SETTING_REBOOT, m);
  none(s, m, ENTER);
  EXPECT_EQ(SETTINGS_CONFIRM, s.view);
  none(s, m, ENTER);   // No is the default
  EXPECT_EQ(SETTINGS_GROUP, s.view);
  none(s, m, ENTER + BACK);
  EXPECT_EQ(SETTINGS_GROUP, s.view);
  none(s, m, ENTER);
  settingsKey(s, m, K_RIGHT);
  EXPECT_EQ(SettingsResult::REBOOT, settingsKey(s, m, K_ENTER).kind);
}

// ---- Pickers ----

TEST(Settings, PickAnOption) {
  SettingsModel m = usual();
  const struct { Setting setting; std::vector<int32_t> values; } cases[] = {
    { SETTING_TIMEOUT, { 15, 30, 60, 120, 300, 0 } }, { SETTING_MOTION, { 0, 1, 2, 3 } },
    { SETTING_GPS_PERIOD, { 0, 60, 300, 900, 3600 } } };
  for (auto& c : cases) {
    for (size_t from = 0; from < c.values.size(); from++) {
      m.timeout_s = m.gps_period_s = c.values[from];
      if (c.setting == SETTING_MOTION) m.ui.motion = c.values[from];
      SettingsState s = at(c.setting, m);
      none(s, m, ENTER);
      EXPECT_EQ(SETTINGS_PICK, s.view);
      EXPECT_FALSE(s.has_other);
      EXPECT_EQ(from, s.options.sel);   // starts on the current one
      EXPECT_EQ(c.values.size(), s.options.count);
      SettingsState cancelled = s;
      none(cancelled, m, DOWN + BACK);
      EXPECT_EQ(SETTINGS_GROUP, cancelled.view);
      SettingsState same = s;
      none(same, m, ENTER);             // nothing to save
      EXPECT_EQ(SETTINGS_GROUP, same.view);
      if (from + 1 < c.values.size()) {
        none(s, m, DOWN);
        isSet(c.setting, c.values[from + 1], settingsKey(s, m, K_ENTER));
        EXPECT_EQ(SETTINGS_GROUP, s.view);
      }
    }
  }
}

TEST(Settings, AValueThatIsNotAPreset) {
  SettingsModel m = usual();
  m.timeout_s = 45;
  EXPECT_EQ("45 s", value(SETTING_TIMEOUT, m));
  SettingsState s = at(SETTING_TIMEOUT, m);
  none(s, m, ENTER);
  EXPECT_TRUE(s.has_other);
  EXPECT_EQ(7, s.options.count);
  EXPECT_EQ(0, s.options.sel);
  SettingsState kept = s;
  none(kept, m, ENTER);   // not rewritten
  none(s, m, DOWN);
  isSet(SETTING_TIMEOUT, 15, settingsKey(s, m, K_ENTER));

  m.timeout_s = UINT32_MAX;
  s = at(SETTING_TIMEOUT, m);
  none(s, m, ENTER);
  m.timeout_s = 15;       // put it back: all 32 bits survive
  SettingsResult r = settingsKey(s, m, K_ENTER);
  EXPECT_EQ(UINT32_MAX, (uint32_t)r.value);
}

TEST(Settings, TheAppChangesWhatIsBeingPicked) {
  SettingsModel m = usual();
  m.timeout_s = 45;
  SettingsState s = at(SETTING_TIMEOUT, m);
  none(s, m, ENTER + DOWN + DOWN);   // on "30 s"
  m.timeout_s = 90;                  // the options stay where they are
  scene("settings-pick-timeout-changed", s, m);
  isSet(SETTING_TIMEOUT, 30, settingsKey(s, m, K_ENTER));

  m.timeout_s = 15;
  s = at(SETTING_TIMEOUT, m);
  none(s, m, ENTER + DOWN);
  m.timeout_s = 30;                  // to the very one that is selected
  none(s, m, ENTER);
}

// ---- Editors ----

TEST(Settings, EditTxPower) {
  SettingsModel m = usual();
  m.tx_dbm = 20;
  SettingsState s = at(SETTING_TX_POWER, m);
  none(s, m, ENTER + DOWN + DOWN + DOWN);
  EXPECT_EQ(17, s.value);
  SettingsState discarded = s;
  none(discarded, m, BACK);
  EXPECT_EQ(SETTINGS_GROUP, discarded.view);
  isSet(SETTING_TX_POWER, 17, settingsKey(s, m, K_ENTER));
  EXPECT_EQ(SETTINGS_GROUP, s.view);

  s = at(SETTING_TX_POWER, m);
  none(s, m, ENTER);
  for (int i = 0; i < 50; i++) none(s, m, UP);
  EXPECT_EQ(22, s.value);
  for (int i = 0; i < 50; i++) none(s, m, DOWN);
  EXPECT_EQ(-9, s.value);
  isSet(SETTING_TX_POWER, -9, settingsKey(s, m, K_ENTER));

  // From the CLI: more than the radio can do, or less
  for (int bad : { 30, -20 }) {
    m.tx_dbm = bad;
    s = at(SETTING_TX_POWER, m);
    none(s, m, ENTER);
    EXPECT_EQ(bad > 0 ? 22 : -9, s.value);
    scene(bad > 0 ? "settings-edit-tx-above" : "settings-edit-tx-below", s, m);
    SettingsState back = s;
    none(back, m, BACK);
    SettingsState fixed = s;
    m.tx_dbm = 10;           // the app has corrected it meanwhile
    none(fixed, m, ENTER);
    m.tx_dbm = bad;
    isSet(SETTING_TX_POWER, bad > 0 ? 22 : -9, settingsKey(s, m, K_ENTER));
  }
}

TEST(Settings, ABrokenTimeZoneIsUtc) {
  for (float bad : { NAN, INFINITY, -INFINITY, 99.0f, -12.5f, 14.25f, 1e30f }) {
    char buf[12];
    EXPECT_EQ(0, timeZoneSeconds(bad)) << bad;
    formatTimeZone(buf, sizeof(buf), timeZoneSeconds(bad) / 60);
    EXPECT_STREQ("UTC+0", buf);
    SettingsModel m = usual();
    m.tz_hours = bad;
    EXPECT_EQ("UTC+0", value(SETTING_TIME_ZONE, m));
    SettingsState s = at(SETTING_TIME_ZONE, m);
    none(s, m, ENTER + BACK + ENTER);
    isSet(SETTING_TIME_ZONE, 0, settingsKey(s, m, K_ENTER));   // saved: valid from now on
  }
  const struct { float hours; int32_t seconds; } good[] = { { 14, 50400 }, { -12, -43200 }, { 5.5f, 19800 }, { -3.5f, -12600 }, { 5.75f, 20700 }, { 0, 0 } };
  for (auto& c : good) EXPECT_EQ(c.seconds, timeZoneSeconds(c.hours));
}

TEST(Settings, TimeZoneSteps) {
  SettingsModel m = usual();
  const struct { int from, up, down; } cases[] = {
    { 0, 30, -30 }, { -30, 0, -60 }, { 30, 60, 0 }, { 330, 360, 300 }, { -210, -180, -240 },
    { 345, 360, 330 }, { -345, -330, -360 }, { 5, 30, 0 }, { -5, 0, -30 },   // from between two steps
    { 840, 840, 810 }, { -720, -690, -720 }, { 830, 840, 810 }, { 1000, 840, 840 }, { -1000, -720, -720 } };
  for (auto& c : cases) {
    EXPECT_EQ(c.up, settingStep(SETTING_TIME_ZONE, m, c.from, 1)) << c.from;
    EXPECT_EQ(c.down, settingStep(SETTING_TIME_ZONE, m, c.from, -1)) << c.from;
  }
  // All the way through, on the half hours only
  int16_t v = TIME_ZONE_MIN;
  int steps = 0;
  for (; v < TIME_ZONE_MAX; steps++) {
    int16_t next = settingStep(SETTING_TIME_ZONE, m, v, 1);
    ASSERT_EQ(v + 30, next);
    ASSERT_EQ(v, settingStep(SETTING_TIME_ZONE, m, next, -1));
    v = next;
  }
  EXPECT_EQ(52, steps);
}

TEST(Settings, TimeZoneText) {
  const struct { int minutes; const char* text; } cases[] = {
    { 0, "UTC+0" }, { 330, "UTC+5:30" }, { -210, "UTC-3:30" }, { -30, "UTC-0:30" }, { 30, "UTC+0:30" }, { 840, "UTC+14" },
    { -720, "UTC-12" }, { -300, "UTC-5" }, { 345, "UTC+5:45" }, { -690, "UTC-11:30" }, { 62, "UTC+1:02" } };
  for (auto& c : cases) {
    char buf[12];
    formatTimeZone(buf, sizeof(buf), c.minutes);
    EXPECT_STREQ(c.text, buf);
  }
}

TEST(Settings, EditTimeZone) {
  SettingsModel m = usual();
  m.tz_hours = -4;
  SettingsState s = at(SETTING_TIME_ZONE, m);
  none(s, m, ENTER + UP);
  isSet(SETTING_TIME_ZONE, -210, settingsKey(s, m, K_ENTER));
  m.tz_hours = 5.75f;   // a quarter hour from the app stays, unless it is changed here
  s = at(SETTING_TIME_ZONE, m);
  none(s, m, ENTER + ENTER);
  EXPECT_EQ(SETTINGS_GROUP, s.view);
}

TEST(Settings, TheAppChangesWhatIsBeingEdited) {
  SettingsModel m = usual();
  m.tx_dbm = 20;
  SettingsState s = at(SETTING_TX_POWER, m);
  none(s, m, ENTER);
  m.tx_dbm = 10;
  EXPECT_EQ(20, s.value);
  none(s, m, ENTER);        // untouched here: the app's value stays
  none(s, m, ENTER + DOWN);
  EXPECT_EQ(9, s.value);
  m.tx_dbm = 15;
  isSet(SETTING_TX_POWER, 9, settingsKey(s, m, K_ENTER));   // what was on screen
}

TEST(Settings, Spans) {
  const struct { uint32_t s; const char* text; } cases[] = {
    { 1, "1 s" }, { 59, "59 s" }, { 60, "1 min" }, { 90, "90 s" }, { 300, "5 min" }, { 3600, "1 h" }, { 5400, "90 min" },
    { 86400, "24 h" }, { 99999, "99999 s" }, { 3599999, "999 h" }, { 3600000, "999+ h" }, { UINT32_MAX, "999+ h" } };
  for (auto& c : cases) {
    char buf[12];
    formatSpan(buf, sizeof(buf), c.s);
    EXPECT_STREQ(c.text, buf);
  }
}

// Any key at any time, while everything changes: always drawn inside the screen, and every
// value that comes back is a valid one
TEST(Settings, RandomKeys) {
  std::mt19937 rng(7);
  SettingsModel m = usual();
  SettingsState s = root();
  std::set<int> seen;
  const char keys[] = { K_UP, K_DOWN, K_DOWN, K_LEFT, K_RIGHT, K_ENTER, K_ENTER, K_BACK };
  for (int i = 0; i < 100000; i++) {
    if (rng() % 10 == 0) {
      m.timeout_s = rng() % 2 ? rng() : 60;
      m.gps_period_s = rng() % 2 ? rng() : 300;
      m.tz_hours = rng() % 8 ? ((int)(rng() % 1561) - 720) / 60.0f : NAN;
      m.tx_dbm = (int)(rng() % 60) - 20;
      m.ui.motion = rng() % 4;
      m.gps = (SettingsGps)(1 + rng() % 3);
      m.pin = rng() % 2 ? 0 : rng() % 1000000;
    }
    SettingsResult r = settingsKey(s, m, keys[rng() % sizeof(keys)]);
    if (r.kind == SettingsResult::EXIT) {
      if (rng() % 2) settingsOpen(s);
      else settingsOpenGroup(s, (SettingsGroup)(rng() % SETTINGS_GROUPS));
    } else if (r.kind == SettingsResult::SET) {
      seen.insert(r.setting);
      if (r.setting == SETTING_TX_POWER) { ASSERT_TRUE(r.value >= -9 && r.value <= 22); }
      else if (r.setting == SETTING_TIME_ZONE) { ASSERT_TRUE(r.value >= -720 && r.value <= 840 && (r.value % 30 == 0 || r.value == s.opened_at)); }
      else if (r.setting == SETTING_MOTION) { ASSERT_TRUE(r.value >= 0 && r.value <= 3); }
      else if (r.setting != SETTING_TIMEOUT && r.setting != SETTING_GPS_PERIOD) { ASSERT_TRUE(r.value == 0 || r.value == 1); }
    }
    FramebufferDisplay d;
    renderSettings(d, s, m);
    ASSERT_EQ(0, d.oob_writes);
  }
  EXPECT_EQ(14u, seen.size());   // everything that can be changed was
}
