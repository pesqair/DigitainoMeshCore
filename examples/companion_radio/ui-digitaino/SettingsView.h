#pragma once

// The Settings section: a list of groups, the settings of each, and the views that change one.
// Pure: the caller fills a SettingsModel with the live values for each call, only SettingsState
// lives between calls. A new value is returned, the caller applies and saves it.

#include "UIKit.h"

enum SettingsGroup : uint8_t {
  GROUP_DISPLAY,
  GROUP_SOUND,
  GROUP_RADIO,
  GROUP_GPS,
  GROUP_BLUETOOTH,
  GROUP_SYSTEM,
  SETTINGS_GROUPS
};

enum Setting : uint8_t {        // value in SettingsResult:
  SETTING_TIMEOUT,              // seconds, 0: never
  SETTING_TIME_ZONE,            // minutes
  SETTING_BAR_VOLTAGE,          // 0 or 1, as all that are not described
  SETTING_BAR_SIGNAL,
  SETTING_BAR_SPEED,
  SETTING_MUTE,
  SETTING_BEEP_WITH_APP,
  SETTING_TX_POWER,             // dBm
  SETTING_AUTO_PING,
  SETTING_MOTION,               // MotionMode
  SETTING_FREQUENCY,            // these are only shown
  SETTING_SPREADING,
  SETTING_BANDWIDTH,
  SETTING_CODING,
  SETTING_GPS,
  SETTING_ADVERT_POSITION,
  SETTING_GPS_PERIOD,           // seconds, 0: continuous
  SETTING_BLUETOOTH,
  SETTING_PIN,
  SETTING_NAME,
  SETTING_VERSION,
  SETTING_BUILT,
  SETTING_BATTERY,
  SETTING_REBOOT,
  SETTINGS_COUNT
};

enum MotionMode : uint8_t { MOTION_OFF, MOTION_AUTO, MOTION_BIKE, MOTION_DRIVE };

enum SettingsGps : uint8_t {
  SET_GPS_UNSUPPORTED,          // not in this build: no GPS settings
  SET_GPS_MISSING,              // none was found
  SET_GPS_OFF,
  SET_GPS_ON,
};

// What NodePrefs::ui_flags holds. Nothing else knows its bits.
struct UiFlags {
  bool bar_voltage;             // in the status bar, instead of the battery icon
  bool bar_signal, bar_speed;
  bool beep_with_app;           // beep for messages also while the app is connected
  bool auto_ping;
  uint8_t motion;               // MotionMode
};
UiFlags readUiFlags(uint8_t flags);
uint8_t writeUiFlags(uint8_t flags, const UiFlags& values);   // keeps the bits that have no meaning
// `flags` with a new value for one of the settings that are in there; the same for any other
uint8_t uiFlagsWith(uint8_t flags, Setting setting, int32_t value);

static const int16_t TX_POWER_MIN = -9;                             // dBm
static const int16_t TIME_ZONE_MIN = -12 * 60, TIME_ZONE_MAX = 14 * 60;   // minutes
static const int16_t TIME_ZONE_STEP = 30;

struct SettingsModel {
  uint32_t timeout_s;
  float tz_hours;               // as saved, whatever that is
  UiFlags ui;

  bool has_buzzer, muted;

  int8_t tx_dbm, tx_max;        // tx_dbm as saved: it can be more than tx_max
  float freq_mhz, bw_khz;
  uint8_t sf, cr;

  SettingsGps gps;
  bool advert_position;
  uint32_t gps_period_s;

  bool has_bluetooth, bluetooth;
  uint32_t pin;                 // the one in use, 0: none
  uint32_t pin_saved;           // for the next start, 0: none
  uint32_t pin_saved_at_start;  // what pin_saved was then
  bool pin_random;              // without a saved one: a new one at every start

  const char* name;             // in the display's character set
  const char* version;
  const char* build_date;
  uint16_t battery_mv;
};

enum SettingsView : uint8_t { SETTINGS_ROOT, SETTINGS_GROUP, SETTINGS_PICK, SETTINGS_EDIT, SETTINGS_CONFIRM };

struct SettingsState {
  SettingsView view;
  bool direct;                  // the group was opened from another page: Back leaves
  SettingsGroup group;
  uikit::ListState root, rows, options;

  Setting setting;              // the one that is picked or edited
  bool has_other;               // its value was none of the options when the list was opened,
  uint32_t other;               // so it is offered too. The options never change while it is open.
  int16_t opened_at, value;     // the editor works on a copy
  uikit::ConfirmState confirm;
};

struct SettingsResult {
  enum Kind : uint8_t {
    NONE,
    EXIT,
    SET,                        // apply and save `value`
    INFO,                       // nothing to change here: show settingInfo()
    REBOOT,                     // confirmed
  } kind;
  Setting setting;
  int32_t value;
};

void settingsOpen(SettingsState& s);
void settingsOpenGroup(SettingsState& s, SettingsGroup group);   // Back leaves the section
// Draws only y >= 14; the caller draws the status bar.
void renderSettings(DisplayDriver& d, const SettingsState& s, const SettingsModel& m);
SettingsResult settingsKey(SettingsState& s, const SettingsModel& m, char key);

// The settings of a group in this build. `out`: room for SETTINGS_COUNT.
uint8_t groupSettings(SettingsGroup group, const SettingsModel& m, Setting* out);
// The text at the right of a row. May be empty.
void settingValue(char* buf, size_t n, Setting setting, const SettingsModel& m);
// Where something comes from that can't be changed here. At most 20 characters, except for a
// longer firmware version.
const char* settingInfo(Setting setting, const SettingsModel& m);

// Of a saved time zone. 0 if that is not a number, or out of range.
int32_t timeZoneSeconds(float hours);
void formatTimeZone(char* buf, size_t n, int minutes);   // "UTC+0", "UTC-3:30"
void formatSpan(char* buf, size_t n, uint32_t seconds);  // "15 s", "5 min", "1 h", at most 7 characters
// The next value of the editor. Half hours for the time zone, also when it starts between two.
int16_t settingStep(Setting setting, const SettingsModel& m, int16_t value, int dir);
