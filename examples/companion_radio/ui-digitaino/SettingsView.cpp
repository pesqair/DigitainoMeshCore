#include "SettingsView.h"

#include <math.h>
#include <stdio.h>
#include "RadioView.h"

using namespace uikit;

// The arrows of the display's font
#define ARROW_UP   "\x18"
#define ARROW_DOWN "\x19"

enum Kind : uint8_t { TOGGLE, CHOICE, NUMBER, ACTION, INFORMATION };

struct SettingDef {
  SettingsGroup group;
  Kind kind;
  const char* label;    // up to 15 characters fit beside "Off"
  const char* title;    // of the view that changes it. NULL: the label
};

static const SettingDef SETTINGS[] = {   // by Setting, which is also their order on screen
  { GROUP_DISPLAY,   CHOICE,      "Screen off",       "Screen off after" },
  { GROUP_DISPLAY,   NUMBER,      "Time zone",        NULL },
  { GROUP_DISPLAY,   TOGGLE,      "Voltage in bar",   NULL },
  { GROUP_DISPLAY,   TOGGLE,      "Signal in bar",    NULL },
  { GROUP_DISPLAY,   TOGGLE,      "Speed in bar",     NULL },
  { GROUP_SOUND,     TOGGLE,      "Mute",             NULL },
  { GROUP_SOUND,     TOGGLE,      "Beep with app",    NULL },
  { GROUP_RADIO,     NUMBER,      "TX power",         NULL },
  { GROUP_RADIO,     TOGGLE,      "Automatic pings",  NULL },
  { GROUP_RADIO,     CHOICE,      "Motion mode",      NULL },
  { GROUP_RADIO,     INFORMATION, "Frequency",        NULL },
  { GROUP_RADIO,     INFORMATION, "Spreading factor", NULL },
  { GROUP_RADIO,     INFORMATION, "Bandwidth",        NULL },
  { GROUP_RADIO,     INFORMATION, "Coding rate",      NULL },
  { GROUP_GPS,       TOGGLE,      "GPS",              NULL },
  { GROUP_GPS,       TOGGLE,      "Advert position",  NULL },
  { GROUP_GPS,       CHOICE,      "Period",           "GPS period" },
  { GROUP_BLUETOOTH, TOGGLE,      "Bluetooth",        NULL },
  { GROUP_BLUETOOTH, INFORMATION, "Pairing PIN",      NULL },
  { GROUP_SYSTEM,    INFORMATION, "Name",             NULL },
  { GROUP_SYSTEM,    INFORMATION, "Version",          NULL },
  { GROUP_SYSTEM,    INFORMATION, "Built",            NULL },
  { GROUP_SYSTEM,    INFORMATION, "Battery",          NULL },
  { GROUP_SYSTEM,    ACTION,      "Reboot",           NULL },
};
static_assert(sizeof(SETTINGS) / sizeof(SETTINGS[0]) == SETTINGS_COUNT, "one for each Setting");

static const char* const GROUP_NAMES[] = { "Display", "Sound", "Radio", "GPS", "Bluetooth", "System" };
static_assert(sizeof(GROUP_NAMES) / sizeof(GROUP_NAMES[0]) == SETTINGS_GROUPS, "one for each SettingsGroup");

static const uint32_t TIMEOUTS[] = { 15, 30, 60, 120, 300, 0 };
static const uint32_t MOTIONS[] = { MOTION_OFF, MOTION_AUTO, MOTION_BIKE, MOTION_DRIVE };
static const uint32_t PERIODS[] = { 0, 60, 300, 900, 3600 };
static const uint8_t OPTIONS_MAX = 7;   // the longest of these, and a value that is not in it

// ---- The saved form of some ----

enum UiFlagBits : uint8_t {
  UI_FLAG_VOLTAGE = 0x01,
  UI_FLAG_SIGNAL = 0x02,
  UI_FLAG_SPEED = 0x04,
  UI_FLAG_BEEP_WITH_APP = 0x08,
  UI_FLAG_NO_AUTO_PING = 0x10,   // 0, the default, is on
  UI_FLAGS_MOTION = 0x60,
  UI_FLAGS_KNOWN = 0x7F,
};
static const uint8_t UI_MOTION_SHIFT = 5;

UiFlags readUiFlags(uint8_t flags) {
  UiFlags v;
  v.bar_voltage = flags & UI_FLAG_VOLTAGE;
  v.bar_signal = flags & UI_FLAG_SIGNAL;
  v.bar_speed = flags & UI_FLAG_SPEED;
  v.beep_with_app = flags & UI_FLAG_BEEP_WITH_APP;
  v.auto_ping = !(flags & UI_FLAG_NO_AUTO_PING);
  v.motion = (flags & UI_FLAGS_MOTION) >> UI_MOTION_SHIFT;
  return v;
}

uint8_t writeUiFlags(uint8_t flags, const UiFlags& v) {
  flags &= ~UI_FLAGS_KNOWN;
  if (v.bar_voltage) flags |= UI_FLAG_VOLTAGE;
  if (v.bar_signal) flags |= UI_FLAG_SIGNAL;
  if (v.bar_speed) flags |= UI_FLAG_SPEED;
  if (v.beep_with_app) flags |= UI_FLAG_BEEP_WITH_APP;
  if (!v.auto_ping) flags |= UI_FLAG_NO_AUTO_PING;
  return flags | ((v.motion << UI_MOTION_SHIFT) & UI_FLAGS_MOTION);
}

uint8_t uiFlagsWith(uint8_t flags, Setting setting, int32_t value) {
  UiFlags v = readUiFlags(flags);
  switch (setting) {
    case SETTING_BAR_VOLTAGE:   v.bar_voltage = value; break;
    case SETTING_BAR_SIGNAL:    v.bar_signal = value; break;
    case SETTING_BAR_SPEED:     v.bar_speed = value; break;
    case SETTING_BEEP_WITH_APP: v.beep_with_app = value; break;
    case SETTING_AUTO_PING:     v.auto_ping = value; break;
    case SETTING_MOTION:        v.motion = value; break;
    default: break;
  }
  return writeUiFlags(flags, v);
}

static bool timeZoneValid(float hours) { return hours * 60 >= TIME_ZONE_MIN && hours * 60 <= TIME_ZONE_MAX; }   // not for NaN

int32_t timeZoneSeconds(float hours) { return timeZoneValid(hours) ? (int32_t)(hours * 3600.0f) : 0; }

// ---- What there is, and its value ----

static bool groupVisible(uint8_t group, const SettingsModel& m) {
  if (group == GROUP_GPS) return m.gps != SET_GPS_UNSUPPORTED;
  if (group == GROUP_BLUETOOTH) return m.has_bluetooth;
  return true;
}

static uint8_t visibleGroups(const SettingsModel& m, SettingsGroup* out) {
  uint8_t n = 0;
  for (uint8_t g = 0; g < SETTINGS_GROUPS; g++) {
    if (groupVisible(g, m)) out[n++] = (SettingsGroup)g;
  }
  return n;
}

static bool settingVisible(Setting setting, const SettingsModel& m) {
  switch (setting) {
    case SETTING_BAR_SPEED:
    case SETTING_MOTION: return m.gps != SET_GPS_UNSUPPORTED;
    case SETTING_MUTE:   return m.has_buzzer;
    case SETTING_PIN:    return m.pin != 0;
    default:             return true;
  }
}

uint8_t groupSettings(SettingsGroup group, const SettingsModel& m, Setting* out) {
  uint8_t n = 0;
  if (!groupVisible(group, m)) return 0;
  for (uint8_t i = 0; i < SETTINGS_COUNT; i++) {
    if (SETTINGS[i].group == group && settingVisible((Setting)i, m)) out[n++] = (Setting)i;
  }
  return n;
}

void formatTimeZone(char* buf, size_t n, int minutes) {
  int mins = minutes < 0 ? -minutes : minutes;
  char sign = minutes < 0 ? '-' : '+';
  if (mins % 60) snprintf(buf, n, "UTC%c%d:%02d", sign, mins / 60, mins % 60);
  else snprintf(buf, n, "UTC%c%d", sign, mins / 60);
}

void formatSpan(char* buf, size_t n, uint32_t seconds) {
  if (seconds >= 1000 * 3600UL) snprintf(buf, n, "999+ h");
  else if (seconds >= 100000 || (seconds >= 3600 && seconds % 3600 == 0)) snprintf(buf, n, "%lu h", (unsigned long)(seconds / 3600));
  else if (seconds >= 60 && seconds % 60 == 0) snprintf(buf, n, "%lu min", (unsigned long)(seconds / 60));
  else snprintf(buf, n, "%lu s", (unsigned long)seconds);
}

static void formatOption(char* buf, size_t n, Setting setting, uint32_t value) {
  static const char* const MODES[] = { "Off", "Auto", "Bike", "Drive" };   // by MotionMode
  if (setting == SETTING_MOTION) snprintf(buf, n, "%s", value <= MOTION_DRIVE ? MODES[value] : "?");
  else if (value == 0) snprintf(buf, n, "%s", setting == SETTING_TIMEOUT ? "Never" : "Continuous");
  else formatSpan(buf, n, value);
}

static void formatNumber(char* buf, size_t n, Setting setting, int value) {
  if (setting == SETTING_TIME_ZONE) formatTimeZone(buf, n, value);
  else snprintf(buf, n, "%d dBm", value);
}

// Of a CHOICE
static uint32_t currentOption(Setting setting, const SettingsModel& m) {
  if (setting == SETTING_TIMEOUT) return m.timeout_s;
  return setting == SETTING_MOTION ? m.ui.motion : m.gps_period_s;
}

// Of a NUMBER
static int16_t currentNumber(Setting setting, const SettingsModel& m) {
  return setting == SETTING_TIME_ZONE ? lroundf(timeZoneSeconds(m.tz_hours) / 60.0f) : m.tx_dbm;
}

// Of a TOGGLE
static bool isOn(Setting setting, const SettingsModel& m) {
  switch (setting) {
    case SETTING_BAR_VOLTAGE:    return m.ui.bar_voltage;
    case SETTING_BAR_SIGNAL:     return m.ui.bar_signal;
    case SETTING_BAR_SPEED:      return m.ui.bar_speed;
    case SETTING_MUTE:           return m.muted;
    case SETTING_BEEP_WITH_APP:  return m.ui.beep_with_app;
    case SETTING_AUTO_PING:      return m.ui.auto_ping;
    case SETTING_GPS:            return m.gps == SET_GPS_ON;
    case SETTING_ADVERT_POSITION: return m.advert_position;
    case SETTING_BLUETOOTH:      return m.bluetooth;
    default:                     return false;
  }
}

void settingValue(char* buf, size_t n, Setting setting, const SettingsModel& m) {
  buf[0] = 0;
  switch (SETTINGS[setting].kind) {
    case TOGGLE:
      if (setting == SETTING_GPS && m.gps == SET_GPS_MISSING) snprintf(buf, n, "None");
      else snprintf(buf, n, "%s", isOn(setting, m) ? "On" : "Off");
      return;
    case CHOICE:
      formatOption(buf, n, setting, currentOption(setting, m));
      return;
    case NUMBER:
      formatNumber(buf, n, setting, currentNumber(setting, m));
      return;
    case ACTION:
      return;
    case INFORMATION:
      break;
  }
  switch (setting) {
    case SETTING_FREQUENCY: snprintf(buf, n, "%.3f", m.freq_mhz); break;
    case SETTING_SPREADING: snprintf(buf, n, "%u", (unsigned)m.sf); break;
    case SETTING_BANDWIDTH: formatBandwidth(buf, n, m.bw_khz); break;
    case SETTING_CODING:    snprintf(buf, n, "4/%u", (unsigned)m.cr); break;
    case SETTING_PIN:       snprintf(buf, n, "%06lu", (unsigned long)m.pin); break;
    case SETTING_NAME:      snprintf(buf, n, "%s", m.name); break;
    case SETTING_VERSION:   snprintf(buf, n, "%.*s", (int)strcspn(m.version, "-"), m.version); break;   // no commit
    case SETTING_BUILT:     snprintf(buf, n, "%s", m.build_date); break;
    case SETTING_BATTERY:   snprintf(buf, n, "%.2f V", m.battery_mv / 1000.0f); break;
    default: break;
  }
}

static const char* pinInfo(const SettingsModel& m) {
  static const char LATER[] = "New PIN at restart";   // it was changed: the one shown is still in use
  if (m.pin_saved != 0) return m.pin_saved == m.pin ? "Set in the app" : LATER;
  if (m.pin_saved_at_start != 0) return LATER;
  return m.pin_random ? "New at every start" : "Set by the firmware";
}

const char* settingInfo(Setting setting, const SettingsModel& m) {
  switch (setting) {
    case SETTING_GPS:
    case SETTING_GPS_PERIOD: return "No GPS found";
    case SETTING_PIN:     return pinInfo(m);
    case SETTING_VERSION: return m.version;   // with the commit
    case SETTING_BUILT:   return "Firmware build date";
    case SETTING_BATTERY: return "Measured now";
    default:              return "Set in the app";
  }
}

// What the first page says about a group
static void groupSummary(char* buf, size_t n, SettingsGroup group, const SettingsModel& m) {
  buf[0] = 0;
  switch (group) {
    case GROUP_SOUND:     if (m.has_buzzer) snprintf(buf, n, "%s", m.muted ? "Muted" : "On"); break;
    case GROUP_RADIO:     settingValue(buf, n, SETTING_TX_POWER, m); break;
    case GROUP_GPS:       settingValue(buf, n, SETTING_GPS, m); break;
    case GROUP_BLUETOOTH: settingValue(buf, n, SETTING_BLUETOOTH, m); break;
    default: break;
  }
}

// ---- Options of a CHOICE ----

static uint8_t options(const SettingsState& s, uint32_t* out) {
  const uint32_t* from = PERIODS;
  uint8_t count = sizeof(PERIODS) / sizeof(PERIODS[0]), n = 0;
  if (s.setting == SETTING_TIMEOUT) {
    from = TIMEOUTS;
    count = sizeof(TIMEOUTS) / sizeof(TIMEOUTS[0]);
  } else if (s.setting == SETTING_MOTION) {
    from = MOTIONS;
    count = sizeof(MOTIONS) / sizeof(MOTIONS[0]);
  }
  static_assert(sizeof(TIMEOUTS) / sizeof(TIMEOUTS[0]) < OPTIONS_MAX && sizeof(PERIODS) / sizeof(PERIODS[0]) < OPTIONS_MAX
                && sizeof(MOTIONS) / sizeof(MOTIONS[0]) < OPTIONS_MAX, "OPTIONS_MAX is too small");
  if (s.has_other) out[n++] = s.other;
  for (uint8_t i = 0; i < count; i++) out[n++] = from[i];
  return n;
}

static void openPicker(SettingsState& s, const SettingsModel& m, Setting setting) {
  uint32_t values[OPTIONS_MAX], current = currentOption(setting, m);
  s.view = SETTINGS_PICK;
  s.setting = setting;
  s.has_other = false;
  s.options = {};
  uint8_t n = options(s, values), i = 0;
  while (i < n && values[i] != current) i++;
  if (i == n) {
    s.has_other = true;
    s.other = current;
    n++;
    i = 0;
  }
  s.options.sel = i;
  listClamp(s.options, n, LIST_ROWS);
}

// ---- Editing a NUMBER ----

static int16_t limit(Setting setting, const SettingsModel& m, bool upper) {
  if (setting == SETTING_TIME_ZONE) return upper ? TIME_ZONE_MAX : TIME_ZONE_MIN;
  return upper ? m.tx_max : TX_POWER_MIN;
}

int16_t settingStep(Setting setting, const SettingsModel& m, int16_t value, int dir) {
  int step = setting == SETTING_TIME_ZONE ? TIME_ZONE_STEP : 1;
  int v = value, off = v % step;   // the sign of off is that of v
  if (off == 0) v += dir > 0 ? step : -step;
  else if (dir > 0) v += off > 0 ? step - off : -off;
  else v -= off > 0 ? off : step + off;
  int lo = limit(setting, m, false), hi = limit(setting, m, true);
  return v < lo ? lo : v > hi ? hi : v;
}

// Of what is saved now: false for a TX power that the radio can't do, or a broken time zone
static bool numberValid(Setting setting, const SettingsModel& m) {
  if (setting == SETTING_TIME_ZONE) return timeZoneValid(m.tz_hours);
  return m.tx_dbm >= TX_POWER_MIN && m.tx_dbm <= m.tx_max;
}

static void openEditor(SettingsState& s, const SettingsModel& m, Setting setting) {
  int16_t v = currentNumber(setting, m), lo = limit(setting, m, false), hi = limit(setting, m, true);
  s.view = SETTINGS_EDIT;
  s.setting = setting;
  s.value = s.opened_at = v < lo ? lo : v > hi ? hi : v;
}

static const char* viewTitle(Setting setting) {
  return SETTINGS[setting].title ? SETTINGS[setting].title : SETTINGS[setting].label;
}

static void renderEditor(DisplayDriver& d, const SettingsState& s, const SettingsModel& m) {
  char buf[12];
  drawHeader(d, viewTitle(s.setting), NULL);
  formatNumber(buf, sizeof(buf), s.setting, s.value);
  d.setTextSize(2);
  d.drawTextCentered(SCREEN_W / 2, 28, buf);
  d.setTextSize(1);
  // Only in the directions that are left
  if (s.value < limit(s.setting, m, true)) {
    d.setCursor(SCREEN_W - CHAR_W, 27);
    d.print(ARROW_UP);
  }
  if (s.value > limit(s.setting, m, false)) {
    d.setCursor(SCREEN_W - CHAR_W, 36);
    d.print(ARROW_DOWN);
  }
  d.drawTextCentered(SCREEN_W / 2, 46, "Press: save");
  d.drawTextCentered(SCREEN_W / 2, 55, "Back: cancel");
}

// ---- Lists ----

// As drawListRow(), but the value gets all the space that the label leaves
static void drawRow(DisplayDriver& d, uint8_t row, bool selected, const char* label, const char* value) {
  drawListRow(d, row, selected, label, NULL);
  int max_w = 126 - (8 + d.getTextWidth(label) + CHAR_W);
  int w = d.getTextWidth(value);
  if (w > max_w) w = max_w;
  if (w > 0) d.drawTextEllipsized(126 - w, LIST_Y + row * LIST_ROW_H, w, value);
}

static void drawListHeader(DisplayDriver& d, const char* title, const ListState& list) {
  char position[8];
  snprintf(position, sizeof(position), "%u/%u", list.sel + 1u, (unsigned)list.count);
  drawHeader(d, title, position);
}

static void renderRoot(DisplayDriver& d, const SettingsState& s, const SettingsModel& m) {
  SettingsGroup groups[SETTINGS_GROUPS];
  ListState list = s.root;
  listClamp(list, visibleGroups(m, groups), LIST_ROWS);
  drawListHeader(d, "Settings", list);
  for (uint8_t row = 0; row < LIST_ROWS && list.top + row < list.count; row++) {
    char value[16];
    uint8_t i = list.top + row;
    groupSummary(value, sizeof(value), groups[i], m);
    drawRow(d, row, i == list.sel, GROUP_NAMES[groups[i]], value);
  }
}

static void renderGroup(DisplayDriver& d, const SettingsState& s, const SettingsModel& m) {
  Setting rows[SETTINGS_COUNT];
  ListState list = s.rows;
  listClamp(list, groupSettings(s.group, m, rows), LIST_ROWS);
  drawListHeader(d, GROUP_NAMES[s.group], list);
  for (uint8_t row = 0; row < LIST_ROWS && list.top + row < list.count; row++) {
    char value[33];
    uint8_t i = list.top + row;
    settingValue(value, sizeof(value), rows[i], m);
    drawRow(d, row, i == list.sel, SETTINGS[rows[i]].label, value);
  }
}

static void renderPicker(DisplayDriver& d, const SettingsState& s, const SettingsModel& m) {
  uint32_t values[OPTIONS_MAX];
  ListState list = s.options;
  listClamp(list, options(s, values), LIST_ROWS);
  drawListHeader(d, viewTitle(s.setting), list);
  for (uint8_t row = 0; row < LIST_ROWS && list.top + row < list.count; row++) {
    char text[16];
    uint8_t i = list.top + row;
    formatOption(text, sizeof(text), s.setting, values[i]);
    drawRow(d, row, i == list.sel, text, values[i] == currentOption(s.setting, m) ? "current" : "");
  }
}

void renderSettings(DisplayDriver& d, const SettingsState& s, const SettingsModel& m) {
  switch (s.view) {
    case SETTINGS_ROOT:    renderRoot(d, s, m); break;
    case SETTINGS_GROUP:   renderGroup(d, s, m); break;
    case SETTINGS_PICK:    renderPicker(d, s, m); break;
    case SETTINGS_EDIT:    renderEditor(d, s, m); break;
    case SETTINGS_CONFIRM:
      renderGroup(d, s, m);
      drawConfirm(d, s.confirm);
      break;
  }
}

// ---- Keys ----

void settingsOpen(SettingsState& s) { memset(&s, 0, sizeof(s)); }

void settingsOpenGroup(SettingsState& s, SettingsGroup group) {
  settingsOpen(s);
  s.view = SETTINGS_GROUP;
  s.group = group;
  s.direct = true;
}

static const SettingsResult NOTHING = { SettingsResult::NONE, SETTING_TIMEOUT, 0 };

static SettingsResult rootKey(SettingsState& s, const SettingsModel& m, char key) {
  SettingsGroup groups[SETTINGS_GROUPS];
  listClamp(s.root, visibleGroups(m, groups), LIST_ROWS);
  if (listKey(s.root, key, LIST_ROWS)) return NOTHING;
  uint8_t k = (uint8_t)key;
  if (k == KEY_CANCEL) return { SettingsResult::EXIT, SETTING_TIMEOUT, 0 };
  if (k == KEY_ENTER) {
    s.view = SETTINGS_GROUP;
    s.group = groups[s.root.sel];
    s.rows = {};
  }
  return NOTHING;
}

static SettingsResult groupKey(SettingsState& s, const SettingsModel& m, char key) {
  Setting rows[SETTINGS_COUNT];
  uint8_t n = groupSettings(s.group, m, rows);
  listClamp(s.rows, n, LIST_ROWS);
  if (listKey(s.rows, key, LIST_ROWS)) return NOTHING;
  uint8_t k = (uint8_t)key;
  if (k == KEY_CANCEL) {
    if (s.direct) return { SettingsResult::EXIT, SETTING_TIMEOUT, 0 };
    s.view = SETTINGS_ROOT;
  }
  if (k != KEY_ENTER || n == 0) return NOTHING;

  Setting setting = rows[s.rows.sel];
  if (m.gps == SET_GPS_MISSING && (setting == SETTING_GPS || setting == SETTING_GPS_PERIOD)) return { SettingsResult::INFO, setting, 0 };
  switch (SETTINGS[setting].kind) {
    case TOGGLE:
      return { SettingsResult::SET, setting, !isOn(setting, m) };
    case CHOICE:
      openPicker(s, m, setting);
      break;
    case NUMBER:
      openEditor(s, m, setting);
      break;
    case ACTION:
      s.confirm = { "Reboot?", false };
      s.view = SETTINGS_CONFIRM;
      break;
    case INFORMATION:
      return { SettingsResult::INFO, setting, 0 };
  }
  return NOTHING;
}

static SettingsResult pickerKey(SettingsState& s, const SettingsModel& m, char key) {
  if (listKey(s.options, key, LIST_ROWS)) return NOTHING;
  uint8_t k = (uint8_t)key;
  if (k != KEY_CANCEL && k != KEY_ENTER) return NOTHING;
  s.view = SETTINGS_GROUP;
  if (k == KEY_CANCEL) return NOTHING;

  uint32_t values[OPTIONS_MAX];
  options(s, values);
  uint32_t v = values[s.options.sel];
  if (v == currentOption(s.setting, m)) return NOTHING;
  return { SettingsResult::SET, s.setting, (int32_t)v };
}

static SettingsResult editorKey(SettingsState& s, const SettingsModel& m, char key) {
  switch ((uint8_t)key) {
    case KEY_UP:
      s.value = settingStep(s.setting, m, s.value, 1);
      break;
    case KEY_DOWN:
      s.value = settingStep(s.setting, m, s.value, -1);
      break;
    case KEY_ENTER:
      s.view = SETTINGS_GROUP;
      // Untouched: do not undo what the app may have set in the meantime, unless what is saved
      // is not valid and so not what was shown
      if (s.value != s.opened_at || !numberValid(s.setting, m)) return { SettingsResult::SET, s.setting, s.value };
      break;
    case KEY_CANCEL:
      s.view = SETTINGS_GROUP;
      break;
  }
  return NOTHING;
}

SettingsResult settingsKey(SettingsState& s, const SettingsModel& m, char key) {
  switch (s.view) {
    case SETTINGS_ROOT:  return rootKey(s, m, key);
    case SETTINGS_GROUP: return groupKey(s, m, key);
    case SETTINGS_PICK:  return pickerKey(s, m, key);
    case SETTINGS_EDIT:  return editorKey(s, m, key);
    case SETTINGS_CONFIRM: {
      ConfirmResult r = confirmKey(s.confirm, key);
      if (r != CONFIRM_NONE) s.view = SETTINGS_GROUP;
      if (r == CONFIRM_YES) return { SettingsResult::REBOOT, SETTING_REBOOT, 0 };
      break;
    }
  }
  return NOTHING;
}
