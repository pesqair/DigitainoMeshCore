#include "UITask.h"
#include <math.h>
#include <helpers/TxtDataHelpers.h>
#include <helpers/AdvertDataHelpers.h>
#include "../MyMesh.h"
#include "target.h"
#ifdef ENABLE_WIFI_INTERFACE
  #include <WiFi.h>
#endif

#define BOOT_SCREEN_MILLIS   3000   // 3 seconds

#ifdef PIN_STATUS_LED
#define LED_ON_MILLIS     20
#define LED_ON_MSG_MILLIS 200
#define LED_CYCLE_MILLIS  4000
#endif

#define LONG_PRESS_MILLIS   1200
#define TOP_BAR_H           14   // height of always-visible top bar

#ifndef UI_RECENT_LIST_SIZE
  #define UI_RECENT_LIST_SIZE 4
#endif

#if UI_HAS_JOYSTICK
  #define PRESS_LABEL "press Enter"
#else
  #define PRESS_LABEL "long press"
#endif

#ifndef PRESET_MSG_COUNT
  #define PRESET_MSG_COUNT 8
#endif
#ifndef PRESET_MSG_1
  #define PRESET_MSG_1 "OK"
#endif
#ifndef PRESET_MSG_2
  #define PRESET_MSG_2 "Help!"
#endif
#ifndef PRESET_MSG_3
  #define PRESET_MSG_3 "On my way"
#endif
#ifndef PRESET_MSG_4
  #define PRESET_MSG_4 "At destination"
#endif
#ifndef PRESET_MSG_5
  #define PRESET_MSG_5 "Yes"
#endif
#ifndef PRESET_MSG_6
  #define PRESET_MSG_6 "No"
#endif
#ifndef PRESET_MSG_7
  #define PRESET_MSG_7 "SOS Emergency"
#endif
#ifndef PRESET_MSG_8
  #define PRESET_MSG_8 ""
#endif
#define PRESET_GPS_INDEX 7

// Runtime preset storage - loaded from /presets.txt or compile-time defaults
#define PRESET_MAX_LEN 48
static char preset_buf[PRESET_MSG_COUNT][PRESET_MAX_LEN];
static const char* preset_defaults[PRESET_MSG_COUNT] = {
  PRESET_MSG_1, PRESET_MSG_2, PRESET_MSG_3, PRESET_MSG_4,
  PRESET_MSG_5, PRESET_MSG_6, PRESET_MSG_7, PRESET_MSG_8
};
static const char* preset_messages[PRESET_MSG_COUNT];

// First empty slot for a new preset text (never the GPS slot), or -1 if full
static int findFreePresetSlot() {
  for (int i = 0; i < PRESET_MSG_COUNT; i++) {
    if (i != PRESET_GPS_INDEX && preset_buf[i][0] == '\0') return i;
  }
  return -1;
}

static void loadPresetsFromFile() {
  // Initialize with compile-time defaults
  for (int i = 0; i < PRESET_MSG_COUNT; i++) {
    strncpy(preset_buf[i], preset_defaults[i], PRESET_MAX_LEN - 1);
    preset_buf[i][PRESET_MAX_LEN - 1] = '\0';
    preset_messages[i] = preset_buf[i];
  }

  // Try to load from /presets.txt (one message per line)
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  File f = InternalFS.open("/presets.txt", FILE_O_READ);
#elif defined(RP2040_PLATFORM)
  File f = LittleFS.open("/presets.txt", "r");
#elif defined(ESP32)
  File f = SPIFFS.open("/presets.txt", "r", false);
#else
  File f;
#endif
  if (f) {
    int idx = 0;
    while (idx < PRESET_MSG_COUNT && f.available()) {
      // Lines are positional: a blank line is an empty slot. Read up to the newline even
      // when the text is full, so the rest of a long line is not taken as the next slot.
      int len = 0;
      while (f.available()) {
        char ch = f.read();
        if (ch == '\n') break;
        if (ch == '\r') continue;
        if (len < PRESET_MAX_LEN - 1) preset_buf[idx][len++] = ch;
      }
      preset_buf[idx][len] = '\0';
      idx++;
    }
    f.close();
    MESH_DEBUG_PRINTLN("Loaded presets from /presets.txt");
  }

  // The GPS slot is always shown as "Send Location", so text in it can't be used:
  // move it to a free slot, or drop it if there is none
  if (preset_buf[PRESET_GPS_INDEX][0] != '\0') {
    int slot = findFreePresetSlot();
    if (slot >= 0) strcpy(preset_buf[slot], preset_buf[PRESET_GPS_INDEX]);
    preset_buf[PRESET_GPS_INDEX][0] = '\0';
  }
}

static void savePresetsToFile() {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  File f = InternalFS.open("/presets.txt", FILE_O_WRITE);
  if (f) { f.truncate(0); f.seek(0); }
#elif defined(RP2040_PLATFORM)
  File f = LittleFS.open("/presets.txt", "w");
#elif defined(ESP32)
  File f = SPIFFS.open("/presets.txt", "w", true);
#else
  File f;
#endif
  if (f) {
    for (int i = 0; i < PRESET_MSG_COUNT; i++) {
      f.print(preset_buf[i]);
      f.print('\n');
    }
    f.close();
    MESH_DEBUG_PRINTLN("Saved presets to /presets.txt");
  }
}

// LiPo discharge curve (1S) -> % capacity remaining.
//
// These are LOADED terminal voltages, not resting/OCV ones. The node is always
// drawing current when it samples (radio idle+GPS+OLED, with TX bursts on top),
// so the cell reads below its resting voltage; feeding a loaded reading into an
// OCV table under-reports state of charge badly through the mid-range plateau.
// Empty is 3.0V — a 1S cell still holds a few percent at 3.4V, where the old
// table already read zero.
static int lipoBattPercent(uint16_t mv) {
  static const struct { uint16_t mv; uint8_t pct; } curve[] = {
    {4200,100},{4160,97},{4120,94},{4080,90},{4040,86},{4000,82},
    {3960,77},{3920,72},{3880,67},{3850,62},{3820,57},{3800,52},
    {3780,47},{3760,42},{3740,37},{3720,32},{3700,28},{3680,24},
    {3660,20},{3640,17},{3610,14},{3580,11},{3550,9},{3500,7},
    {3450,5},{3400,4},{3300,2},{3200,1},{3000,0}
  };
  const int n = sizeof(curve) / sizeof(curve[0]);
  if (mv >= curve[0].mv) return 100;
  for (int i = 1; i < n; i++) {
    if (mv >= curve[i].mv) {   // linear interpolation within this segment
      int span_mv = curve[i - 1].mv - curve[i].mv;
      int span_pct = curve[i - 1].pct - curve[i].pct;
      return curve[i].pct + (int)(mv - curve[i].mv) * span_pct / span_mv;
    }
  }
  return 0;
}

// ----- Known-repeater cache persistence (learned hashes + watch flags) -----
// Text file, one repeater per line: hex hash, then " W" if watched (e.g. "AB34C2 W").
static void loadKnownRepeaters(DigitainoUI* t) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  File f = InternalFS.open("/known_rpts.txt", FILE_O_READ);
#elif defined(RP2040_PLATFORM)
  File f = LittleFS.open("/known_rpts.txt", "r");
#elif defined(ESP32)
  File f = SPIFFS.open("/known_rpts.txt", "r", false);
#else
  File f;
#endif
  if (!f) return;
  int idx = 0;
  while (idx < KNOWN_RPT_MAX && f.available()) {
    char line[16];
    int len = 0;
    while (len < (int)sizeof(line) - 1 && f.available()) {
      char ch = f.read();
      if (ch == '\n') break;
      if (ch == '\r') continue;
      line[len++] = ch;
    }
    line[len] = '\0';
    // Parse hex bytes
    auto& k = t->_known_rpts[idx];
    uint8_t hl = 0;
    int p = 0;
    while (hl < 4 && isxdigit((unsigned char)line[p]) && isxdigit((unsigned char)line[p + 1])) {
      char hx[3] = { line[p], line[p + 1], 0 };
      k.hash[hl++] = (uint8_t)strtol(hx, NULL, 16);
      p += 2;
    }
    if (hl >= 2) {
      k.len = hl;
      k.watched = (strchr(&line[p], 'W') != NULL) ? 1 : 0;
      k.watch_state = 0;
      k.last_alert = 0;
      idx++;
    }
  }
  f.close();
  MESH_DEBUG_PRINTLN("Loaded %d known repeaters", idx);
}

static void saveKnownRepeaters(DigitainoUI* t) {
#if defined(NRF52_PLATFORM) || defined(STM32_PLATFORM)
  InternalFS.remove("/known_rpts.txt");
  File f = InternalFS.open("/known_rpts.txt", FILE_O_WRITE);
#elif defined(RP2040_PLATFORM)
  File f = LittleFS.open("/known_rpts.txt", "w");
#elif defined(ESP32)
  File f = SPIFFS.open("/known_rpts.txt", "w", true);
#else
  File f;
#endif
  if (!f) return;
  for (int i = 0; i < KNOWN_RPT_MAX; i++) {
    auto& k = t->_known_rpts[i];
    if (k.len < 2) continue;
    char line[16];
    int p = 0;
    for (uint8_t b = 0; b < k.len; b++) p += snprintf(line + p, sizeof(line) - p, "%02X", k.hash[b]);
    if (k.watched) p += snprintf(line + p, sizeof(line) - p, " W");
    f.print(line);
    f.print('\n');
  }
  f.close();
  MESH_DEBUG_PRINTLN("Saved known repeaters");
}

#include "icons.h"

class SplashScreen : public UIScreen {
  UITask* _task;
  unsigned long dismiss_after;
  char _version_info[12];

public:
  SplashScreen(UITask* task) : _task(task) {
    // strip off dash and commit hash by changing dash to null terminator
    // e.g: v1.2.3-abcdef -> v1.2.3
    const char *ver = FIRMWARE_VERSION;
    const char *dash = strchr(ver, '-');

    int len = dash ? dash - ver : strlen(ver);
    if (len >= sizeof(_version_info)) len = sizeof(_version_info) - 1;
    memcpy(_version_info, ver, len);
    _version_info[len] = 0;

    dismiss_after = millis() + BOOT_SCREEN_MILLIS;
  }

  int render(DisplayDriver& display) override {
    // meshcore logo
    display.setColor(UIColor::corp_blue);
    int logoWidth = 128;
    display.drawXbm((display.width() - logoWidth) / 2, 3, meshcore_logo, logoWidth, 13);

    // meshcore website
    const char* website = "https://meshcore.io";
    display.setColor(UIColor::primary_txt);
    display.setTextSize(1);
    uint16_t websiteWidth = display.getTextWidth(website);
    display.setCursor((display.width() - websiteWidth) / 2, 22);
    display.print(website);

    // version info
    display.setColor(UIColor::primary_txt);
    display.setTextSize(1);
    display.drawTextCentered(display.width()/2, 35, _version_info);

    display.setColor(UIColor::secondary_txt);
    display.setTextSize(1);
    display.drawTextCentered(display.width()/2, 48, FIRMWARE_BUILD_DATE);

    display.setColor(UIColor::title_txt);
    display.drawTextCentered(display.width()/2, 54, "custom digitaino fw");

    return 1000;
  }

  void poll() override {
    if (millis() >= dismiss_after) {
      _task->gotoHomeScreen();
    }
  }
};

class HomeScreen : public UIScreen {
  friend class UITask;
  enum HomePage {
    FIRST,
    MESSAGES,
#if MESHWX_WEATHER
    WEATHER,
#endif
    PRESETS,
    TRACE,
    RECENT,
    SIGNALS,
    PACKETS,
    RADIO,
    NEARBY,
#if ENV_INCLUDE_GPS == 1
    GPS,
    NAV,
#endif
#if UI_SENSORS_PAGE == 1
    SENSORS,
#endif
    SETTINGS,
    ADVERT,
    SHUTDOWN,
    Count    // keep as last
  };

  UITask* _task;
  mesh::RTCClock* _rtc;
  SensorManager* _sensors;
  NodePrefs* _node_prefs;
  uint8_t _page;
  uint8_t _preset_sel;
  bool _preset_target_choosing; // true = showing Channel/DM sub-menu
  uint8_t _preset_target_sel;   // 0=Channel, 1=DM
  bool _preset_edit_mode;       // true = showing edit/delete sub-menu
  uint8_t _preset_edit_sel;     // selected preset in edit mode
  uint8_t _msg_sel;
  uint8_t _msg_sel_prev;    // to detect selection change and reset scroll
  int _msg_scroll_px;       // horizontal pixel offset for selected message
  bool _msg_detail;         // true = showing message detail/reply view
  uint8_t _msg_detail_scroll; // scroll offset within detail items
  bool _msg_reply_menu;     // true = showing reply type selection (channel msgs only)
  uint8_t _msg_reply_sel;   // 0 = Reply Ch, 1 = Reply DM
  bool _shutdown_init;
  bool _show_voltage;
  bool _show_speed;
  bool _show_snr;
  bool _beep_on_ble;
  bool _auto_tx_check;
  uint8_t _motion_mode_setting;
  int32_t tzSecs() const { return (int32_t)(_node_prefs->tz_offset * 3600.0f); }
  // "GMT+2", "GMT-3:30"
  void formatTz(char* buf, size_t len, const char* prefix) const {
    int mins = abs(tzSecs() / 60);
    char sign = tzSecs() < 0 ? '-' : '+';
    if (mins % 60) snprintf(buf, len, "%s%c%d:%02d", prefix, sign, mins / 60, mins % 60);
    else snprintf(buf, len, "%s%c%d", prefix, sign, mins / 60);
  }
  uint8_t _pkt_sel;  // selected packet in packet log page
  bool _pkt_detail;           // whether detail view is showing
  uint8_t _pkt_detail_scroll; // scroll offset in detail view
  int8_t _path_sel;   // -1 = no repeater selected, 0..N = index into path
  bool _needs_fast_refresh; // true when any visible age < 60s
  float _max_speed;
  float _odometer;          // miles traveled
  unsigned long _odo_last;  // last odometer sample time
  long _odo_last_lat;       // last position latitude (microdegrees)
  long _odo_last_lon;       // last position longitude (microdegrees)
  bool _nav_screen_lock;
  // Waypoint navigation state
  bool _nav_has_waypoint;
  float _nav_wp_lat, _nav_wp_lon;  // decimal degrees
  char _nav_wp_name[12];           // truncated contact name
  bool _page_active;
  uint8_t _settings_sel;
  // Radio page TX power edit state
  bool _radio_edit_mode;          // true = currently adjusting TX power
  int8_t _radio_edit_power;       // value being edited; written to prefs only on ENTER
  uint8_t _ct_filter;  // 0=All, 1=Contacts, 2=Repeaters
  // Message channel filter
  int _msg_vscroll;             // first visible display line in multi-line mode
  uint8_t _msg_filter;          // 0=All, 1+=specific channel filter index
  int _msg_filter_channels[8];  // channel_idx values for each filter option
  int _msg_filter_count;        // total filter options (including "All")
  char _msg_filter_dm_names[4][24]; // DM contact names for filter tabs (negative sentinel entries)
  bool _msg_compose_menu;           // true when showing quick-send overlay
  uint8_t _msg_compose_sel;         // 0=Keyboard, 1..N=preset messages
  bool _msg_target_menu;            // true when showing Channel/DM chooser (All tab)
  uint8_t _msg_target_sel;          // 0=Channel, 1=DM
  AdvertPath recent[UI_RECENT_LIST_SIZE];

  // Cached contact info (persists across page visits)
  struct ContactCache {
    uint8_t pub_key_prefix[4];  // first 4 bytes of pub key for matching
    bool valid;
    // Path info
    bool has_path_info;
    uint8_t path_hops;          // decoded hop count (0 = direct)
    uint8_t path_hash_size;     // bytes per hop in path[] (1..3; 0 treated as 1)
    uint8_t path[MAX_PATH_SIZE];
    int16_t rssi;
    int8_t  snr_x4;
    // Telemetry info
    bool has_telem;
    float voltage;
    float temperature;  // -274 = not available
    // Status info (repeaters)
    bool has_status;
    uint32_t uptime_secs;
    uint16_t batt_mv;
    // GPS from telemetry response
    bool has_gps;
    float gps_lat, gps_lon;  // decimal degrees
  };
  #define CT_CACHE_SIZE 16
  ContactCache _ct_cache[CT_CACHE_SIZE];

  ContactCache* findOrCreateCache(const uint8_t* pub_key) {
    // Find existing
    for (int i = 0; i < CT_CACHE_SIZE; i++) {
      if (_ct_cache[i].valid && memcmp(_ct_cache[i].pub_key_prefix, pub_key, 4) == 0)
        return &_ct_cache[i];
    }
    // Find empty slot
    for (int i = 0; i < CT_CACHE_SIZE; i++) {
      if (!_ct_cache[i].valid) {
        memset(&_ct_cache[i], 0, sizeof(ContactCache));
        memcpy(_ct_cache[i].pub_key_prefix, pub_key, 4);
        _ct_cache[i].valid = true;
        return &_ct_cache[i];
      }
    }
    // Overwrite oldest (slot 0)
    memset(&_ct_cache[0], 0, sizeof(ContactCache));
    memcpy(_ct_cache[0].pub_key_prefix, pub_key, 4);
    _ct_cache[0].valid = true;
    return &_ct_cache[0];
  }

  ContactCache* findCache(const uint8_t* pub_key) {
    for (int i = 0; i < CT_CACHE_SIZE; i++) {
      if (_ct_cache[i].valid && memcmp(_ct_cache[i].pub_key_prefix, pub_key, 4) == 0)
        return &_ct_cache[i];
    }
    return NULL;
  }

  // Contacts page state
  uint8_t _ct_sel;           // selected contact in list
  uint16_t _ct_sorted[64];   // sorted contact indices (favorites first)
  int _ct_count;             // number of contacts in sorted list
  bool _ct_action;           // true = showing action menu for selected contact
  uint8_t _ct_action_sel;    // selected action in menu
  uint8_t _ct_action_count;  // number of available actions
  uint8_t _ct_detail_scroll; // scroll offset in detail/action view
  uint8_t _ct_action_key[PUB_KEY_SIZE]; // pub_key of contact in action menu (stable across re-sorts)
  // Path discovery sub-state
  bool _ct_path_pending;
  unsigned long _ct_path_timeout;
  uint8_t _ct_path_key[PUB_KEY_SIZE];
  bool    _ct_path_found;
  char    _ct_target_name[32];
  // Telemetry sub-state
  bool _ct_telem_pending;
  unsigned long _ct_telem_timeout;
  bool _ct_telem_done;
  // Status sub-state
  bool _ct_status_pending;
  unsigned long _ct_status_timeout;
  bool _ct_status_done;
  // Ping sub-state
  bool _ct_ping_pending;
  unsigned long _ct_ping_timeout;
  bool _ct_ping_done;
  uint32_t _ct_ping_latency;
  float _ct_ping_snr_there;
  float _ct_ping_snr_back;
  // GPS request sub-state
  bool _ct_gps_pending;
  unsigned long _ct_gps_timeout;
  bool _ct_gps_done;     // location received
  bool _ct_gps_no_fix;   // responded but no GPS

  // Nearby scan state
  struct ScanResult {
    bool valid;
    uint8_t pub_key[PUB_KEY_SIZE];
    uint8_t node_type;
    int8_t snr_x4;
    int16_t rssi;
    uint8_t path_len;
    char name[32];
    bool in_contacts;
  };
  #define SCAN_RESULT_SIZE 16
  ScanResult _scan_results[SCAN_RESULT_SIZE];
  int _scan_count;
  bool _scan_active;
  unsigned long _scan_timeout;
  uint32_t _scan_tag;
  uint8_t _scan_sel;
  bool _scan_action;
  uint8_t _scan_action_sel;
  uint8_t _scan_action_count;
  uint8_t _scan_detail_scroll;

  // Signals page state
  uint8_t _sig_sel;
  bool _sig_action;
  uint8_t _sig_action_sel;
  uint8_t _sig_detail_scroll;

  // Weather page state
  uint8_t _wx_view = 0;        // WXV_* below
  uint8_t _wx_sel = 0;         // first forecast row shown, or selected alert / setup row
  bool _wx_detail = false;     // showing one alert
  uint8_t _wx_detail_slot = 0;
  uint8_t _wx_detail_event = 0, _wx_detail_office = 0;   // its identity, in case the slot is reused
  uint16_t _wx_detail_etn = 0;
  bool _wx_pick = false;       // picking a station code
  char _wx_code[5] = "";
  uint8_t _wx_pos = 0;         // letter being changed
  bool _wx_blink = false;      // flips every render: the "!" of an alert over us

  // Interactive status bar
  enum StatusBarItem : uint8_t {
    SB_CLOCK, SB_GPS, SB_ENVELOPE, SB_SPEED,
    SB_SIGNAL, SB_MUTE, SB_BATTERY
  };
  struct SBSlot { StatusBarItem type; int x; int w; };
  #define SB_MAX_SLOTS 7
  SBSlot _sb_slots[SB_MAX_SLOTS];
  uint8_t _sb_count = 0;
  bool _sb_active = false;    // true = user is focused on status bar
  int8_t _sb_sel = 0;         // which slot is selected (0..count-1)
  uint8_t _sb_prev_page = 0;  // page before entering status bar
  bool _sb_prev_active = false; // page_active before entering status bar
  bool _sb_return = false;    // true = current page was launched from status bar

  // Build message filter options by scanning message log for unique channel_idx values and DM contacts
  void rebuildMsgFilters() {
    // The list is newest-first, so a new message can move the selected thread to another
    // index: note which thread it is, and select it again below.
    int sel_ch = -99;
    char sel_dm[24] = "";
    if (_msg_filter > 0 && _msg_filter < _msg_filter_count) {
      sel_ch = _msg_filter_channels[_msg_filter];
      if (sel_ch < 0) strcpy(sel_dm, _msg_filter_dm_names[-sel_ch - 2]);
    }
    _msg_filter_count = 1;  // index 0 = "All"
    _msg_filter_channels[0] = -99;  // sentinel for "All"
    int dm_count = 0;
    for (int i = 0; i < _task->_msg_log_count && _msg_filter_count < 8; i++) {
      int buf_idx = (_task->_msg_log_next - 1 - i + MSG_LOG_SIZE) % MSG_LOG_SIZE;
      auto& entry = _task->_msg_log[buf_idx];
      int ch = entry.channel_idx;
      if (ch >= 0) {
        // Channel message
        bool found = false;
        for (int j = 1; j < _msg_filter_count; j++) {
          if (_msg_filter_channels[j] == ch) { found = true; break; }
        }
        if (!found) {
          _msg_filter_channels[_msg_filter_count++] = ch;
        }
      } else if (ch < 0 && entry.contact_name[0] != '\0' && dm_count < 4) {
        // DM message — check if this contact is already in filters
        bool found = false;
        for (int j = 1; j < _msg_filter_count; j++) {
          if (_msg_filter_channels[j] <= -2) {
            int dm_idx = -_msg_filter_channels[j] - 2;
            if (strcmp(_msg_filter_dm_names[dm_idx], entry.contact_name) == 0) {
              found = true; break;
            }
          }
        }
        if (!found && _msg_filter_count < 8) {
          strncpy(_msg_filter_dm_names[dm_count], entry.contact_name, 23);
          _msg_filter_dm_names[dm_count][23] = '\0';
          _msg_filter_channels[_msg_filter_count++] = -(dm_count + 2);  // -2, -3, -4, -5
          dm_count++;
        }
      }
    }
    _msg_filter = 0;
    for (int j = 1; j < _msg_filter_count && sel_ch != -99; j++) {
      int fval = _msg_filter_channels[j];
      if (sel_ch >= 0 ? (fval == sel_ch)
                      : (fval < 0 && strcmp(_msg_filter_dm_names[-fval - 2], sel_dm) == 0)) {
        _msg_filter = j;
        break;
      }
    }
    if (_msg_filter == 0 && sel_ch != -99) {   // the selected thread is gone: now on "All"
      _msg_compose_menu = false;  // no target to send to
      _msg_sel = 0xFF;  // clamp to newest (bottom) on render
      _msg_sel_prev = 0xFF;
      _msg_scroll_px = 0;
      _msg_vscroll = 0;
    }
  }

  // Check if message passes current filter
  bool msgPassesFilter(int log_index) {
    if (_msg_filter == 0) return true;  // "All" shows everything
    int buf_idx = (_task->_msg_log_next - 1 - log_index + MSG_LOG_SIZE) % MSG_LOG_SIZE;
    auto& entry = _task->_msg_log[buf_idx];
    int fval = _msg_filter_channels[_msg_filter];
    if (fval >= 0) {
      return entry.channel_idx == fval;  // channel filter
    }
    // DM filter: match by contact_name
    int dm_idx = -fval - 2;
    if (dm_idx >= 0 && dm_idx < 4) {
      return entry.channel_idx < 0 && strcmp(entry.contact_name, _msg_filter_dm_names[dm_idx]) == 0;
    }
    return false;
  }

  // Count messages that pass the current filter
  int countFilteredMsgs() {
    int count = 0;
    for (int i = 0; i < _task->_msg_log_count; i++) {
      if (msgPassesFilter(i)) count++;
    }
    return count;
  }

  // Get the log_index of the nth filtered message (0-based, oldest first)
  int getFilteredMsgIndex(int nth) {
    int count = 0;
    for (int i = _task->_msg_log_count - 1; i >= 0; i--) {
      if (msgPassesFilter(i)) {
        if (count == nth) return i;
        count++;
      }
    }
    return -1;
  }

  void rebuildContactsSorted() {
    _ct_count = 0;
    int n = the_mesh.getNumContacts();
    int fav_start = 0, fav_count = 0;
    // First pass: favorites
    for (int i = 0; i < n && _ct_count < 64; i++) {
      ContactInfo ci;
      if (the_mesh.getSavedContact(i, ci) && (ci.flags & 0x01)) {
        if (_ct_filter == 1 && ci.type != ADV_TYPE_CHAT) continue;
        if (_ct_filter == 2 && ci.type != ADV_TYPE_REPEATER) continue;
        _ct_sorted[_ct_count++] = i;
        fav_count++;
      }
    }
    // Second pass: non-favorites
    int nonfav_start = _ct_count;
    for (int i = 0; i < n && _ct_count < 64; i++) {
      ContactInfo ci;
      if (the_mesh.getSavedContact(i, ci) && !(ci.flags & 0x01)) {
        if (_ct_filter == 1 && ci.type != ADV_TYPE_CHAT) continue;
        if (_ct_filter == 2 && ci.type != ADV_TYPE_REPEATER) continue;
        _ct_sorted[_ct_count++] = i;
      }
    }
    int nonfav_count = _ct_count - nonfav_start;
    // Sort each group by lastmod descending (most recently heard first)
    // Simple insertion sort (small N, no stdlib qsort context pointer needed)
    auto sortGroup = [](uint16_t* arr, int count) {
      for (int i = 1; i < count; i++) {
        uint16_t key = arr[i];
        ContactInfo ci_key;
        the_mesh.getSavedContact(key, ci_key);
        int j = i - 1;
        while (j >= 0) {
          ContactInfo ci_j;
          the_mesh.getSavedContact(arr[j], ci_j);
          if (ci_j.lastmod >= ci_key.lastmod) break;
          arr[j + 1] = arr[j];
          j--;
        }
        arr[j + 1] = key;
      }
    };
    sortGroup(&_ct_sorted[fav_start], fav_count);
    sortGroup(&_ct_sorted[nonfav_start], nonfav_count);
    if (_ct_sel >= _ct_count && _ct_count > 0) _ct_sel = _ct_count - 1;
  }

  void reselectContact(const char* name) {
    rebuildContactsSorted();
    ContactInfo ci;
    for (int i = 0; i < _ct_count; i++) {
      if (the_mesh.getSavedContact(_ct_sorted[i], ci) && strcmp(ci.name, name) == 0) {
        _ct_sel = i;
        return;
      }
    }
  }

  // Decode a contact's out_path_len (the encoded packet path_len byte: top 2 bits =
  // hash_size-1, low 6 bits = hop count) into a plain hop count. Returns -1 when the
  // path is unknown/flood-only (OUT_PATH_UNKNOWN). Optionally reports bytes-per-hop.
  static int decodeOutPathHops(uint8_t out_path_len, uint8_t* hash_size_out = NULL) {
    if (out_path_len == OUT_PATH_UNKNOWN) { if (hash_size_out) *hash_size_out = 1; return -1; }
    uint8_t hop_count = out_path_len & 0x3F;
    uint8_t hash_size = (out_path_len >> 6) + 1;
    if (hash_size_out) *hash_size_out = hash_size;
    return hop_count;
  }

  // Find contact by pub_key (stable across re-sorts)
  bool getContactByKey(const uint8_t* pub_key, ContactInfo& out_ci) {
    int n = the_mesh.getNumContacts();
    for (int i = 0; i < n; i++) {
      if (the_mesh.getSavedContact(i, out_ci) && memcmp(out_ci.id.pub_key, pub_key, PUB_KEY_SIZE) == 0) {
        return true;
      }
    }
    return false;
  }

  // Resolve a signal entry's contact name by matching as many advertised hash bytes
  // as we captured (id_hash/id_len), not just the 1-byte id. A short prefix can be
  // ambiguous (e.g. two repeaters both starting 0xAB), so we only return a name when
  // exactly one contact matches — otherwise NULL, so we never show a wrong name.
  const char* resolveSignalName(const DigitainoUI::SignalEntry& se, char* buf, size_t buflen) {
    uint8_t mlen = (se.id_len >= 1 && se.id_len <= PUB_KEY_SIZE) ? se.id_len : 1;
    const uint8_t* mkey = (se.id_len >= 1) ? se.id_hash : &se.id;
    int n = the_mesh.getNumContacts();
    int matches = 0;
    ContactInfo ci;
    for (int i = 0; i < n; i++) {
      if (the_mesh.getSavedContact(i, ci) && memcmp(ci.id.pub_key, mkey, mlen) == 0) {
        if (++matches > 1) return NULL;  // ambiguous prefix — don't guess
        strncpy(buf, ci.name, buflen - 1);
        buf[buflen - 1] = '\0';
      }
    }
    return matches == 1 ? buf : NULL;
  }

  // Resolve a path-hop hash (from a message's stored path) to a unique contact.
  // Message paths often carry only 1 byte per hop, which is ambiguous when two
  // repeaters share that byte (e.g. 0xAB = ABBA and K5TDC). So: try the hop's own
  // bytes first; if that's not unique, borrow a richer advertised hash from the
  // matching signal-table entry (discovery gives repeaters 2-3 byte hashes). Returns
  // 1 = unique (out filled), 0 = no match, 2 = ambiguous (don't guess a target).
  int resolveRepeaterContact(const uint8_t* hash, uint8_t hash_len, ContactInfo& out) {
    if (hash == NULL || hash_len == 0) return 0;
    int m = the_mesh.lookupUniqueContact(hash, hash_len, out);
    if (m == 1) return 1;
    // Enrich short/ambiguous hops from the signal table (same first byte, more bytes).
    for (uint8_t i = 0; i < _task->_signal_count; i++) {
      DigitainoUI::SignalEntry& se = _task->_signals[i];
      if (se.id == hash[0] && se.id_len > hash_len) {
        int m2 = the_mesh.lookupUniqueContact(se.id_hash, se.id_len, out);
        if (m2 == 1) return 1;
        if (m2 >= 2) m = 2;
      }
    }
    return m;  // 0 = none, 2 = ambiguous
  }

  // Renders vertical battery icon (5px wide x 12px tall) at right_edge.
  // Returns new right_x (left edge of battery area) for further right-zone packing.
  int renderVerticalBattery(DisplayDriver& display, int right_edge, uint16_t batteryMilliVolts) {
    if (_show_voltage) {
      // Show voltage as text instead of icon
      char vbuf[8];
      float volts = (float)batteryMilliVolts / 1000.0f;
      snprintf(vbuf, sizeof(vbuf), "%.2fV", volts);
      display.setColor(UIColor::primary_txt);
      display.setTextSize(1);
      int tw = (int)strlen(vbuf) * 6;
      int textX = right_edge - tw;
      display.setCursor(textX, 3);
      display.print(vbuf);
      return textX - 2;
    }

    int pct = lipoBattPercent(batteryMilliVolts);   // LiPo curve, not a linear map

    // Vertical battery: 5px wide x 12px tall (1px cap + 11px body)
    int bw = 5, bh = 11;
    int bx = right_edge - bw;
    int by = 2;  // top of body

    display.setColor(UIColor::primary_txt);
    // Cap (centered on top, 3px wide x 1px)
    display.fillRect(bx + 1, by - 1, 3, 1);
    // Body outline
    display.drawRect(bx, by, bw, bh);
    // Fill segments (4 segments, 3x2 each, bottom-up)
    int segs = 0;
    if (pct >= 88) segs = 4;
    else if (pct >= 63) segs = 3;
    else if (pct >= 38) segs = 2;
    else if (pct >= 13) segs = 1;
    for (int s = 0; s < segs; s++) {
      int sy = by + bh - 2 - s * 2 - 1;  // bottom-up positioning
      display.fillRect(bx + 1, sy, 3, 2);
    }

    return bx - 2;
  }

  void renderStatusBar(DisplayDriver& display) {
    _sb_count = 0;
    SBSlot right_tmp[3]; uint8_t rc = 0;

    display.setColor(UIColor::primary_txt);
    display.setTextSize(1);

    // === RIGHT ZONE (packed from right edge) ===
    int right_x = display.width();

    // 1. Vertical battery
    int batt_x_before = right_x;
    right_x = renderVerticalBattery(display, right_x, _task->getBattMilliVoltsAvg());
    right_tmp[rc++] = {SB_BATTERY, right_x, batt_x_before - right_x};

    // 2. Mute icon (8x8, shown when buzzer is quiet)
#ifdef PIN_BUZZER
    if (_task->isBuzzerQuiet()) {
      right_x -= 8;
      display.setColor(UIColor::warning_txt);
      display.drawXbm(right_x, 3, muted_icon, 8, 8);
      right_tmp[rc++] = {SB_MUTE, right_x, 8};
      right_x -= 2;
    }
#endif

    // 3. Signal bars (when _show_snr is ON)
    // Unified layout: AA ▼[BARS] ▲[BARS] [mute][bat]
    // Draw order (right-to-left): TX bars, RX bars, hex ID
    if (_show_snr) {
      int sig_start = right_x;
      int bars_w = 11;
      int bars_y = 3;

      // Blink arrows on recent activity (300ms on/off)
      bool rx_recent = _task->_last_rx_time > 0 && (millis() - _task->_last_rx_time) < 600;
      bool tx_recent = _task->_last_tx_time > 0 && (millis() - _task->_last_tx_time) < 600;
      bool blink_phase = (millis() / 150) & 1;  // toggles every 150ms
      bool rx_blink_on = rx_recent ? blink_phase : true;
      bool tx_blink_on = tx_recent ? blink_phase : true;
      if (rx_recent || tx_recent) _needs_fast_refresh = true;

      // Motion-aware prune threshold
      unsigned long prune_ms = 300000UL;
      unsigned int ptd = 1;
#if ENV_INCLUDE_GPS == 1
      if (_task->_motion_mode == 2) { ptd = 2; }
      else if (_task->_motion_mode == 3) { ptd = 4; }
      else if (_task->_motion_mode == 1) {
        LocationProvider* nmea = sensors.getLocationProvider();
        if (nmea != NULL && nmea->isValid()) {
          float speed_mph = nmea->getSpeed() / 1000.0f * 1.15078f;
          if (speed_mph >= 25.0f) ptd = 4;
          else if (speed_mph >= 5.0f) ptd = 2;
        }
      }
#endif
      // Phone motion hint boosts pruning cadence even when the radio's GPS is off
      { uint8_t pd = _task->phoneMotionDivisor(); if (pd > ptd) ptd = pd; }
      prune_ms /= ptd;

      // Prune stale entries (>prune_ms since last heard). UITask::loop() also prunes
      // every pass; this keeps the bars honest within a single frame too.
      _task->pruneStaleSignals(prune_ms);

      bool use_cycling = _task->_signal_count > 0 &&
                         (millis() - _task->_signal_time) / 1000 < (prune_ms / 1000);
      bool use_live = !use_cycling &&
                      _task->_last_rx_time > 0 &&
                      (millis() - _task->_last_rx_time) / 1000 < (prune_ms / 1000);

      if (use_cycling) {
        // Pick best repeater (shared scorer: bidi-preferred, then 0.6*TX+0.4*RX w/ weak-leg guard)
        int best = _task->pickBestSignal();
        if (best < 0) best = 0;
        auto& entry = _task->_signals[best];

        // Draw TX bars with up-arrow (▲) on bar 0
        right_x -= bars_w;
        int bars_x = right_x;
        if (tx_blink_on) {
          display.setColor(tx_recent ? UIColor::primary_txt : UIColor::secondary_txt);
          display.fillRect(bars_x + 2, bars_y, 1, 1);
          display.fillRect(bars_x + 1, bars_y + 1, 3, 1);
          display.fillRect(bars_x, bars_y + 2, 5, 1);
        }
        if (entry.has_tx) {
          int tx_bars = 0;
          float tx_snr = (float)entry.tx_snr_x4 / 4.0f;
          if (tx_snr > 10) tx_bars = 4;
          else if (tx_snr > 5) tx_bars = 3;
          else if (tx_snr > 0) tx_bars = 2;
          else if (tx_snr > -10) tx_bars = 1;
          for (int b = 0; b < 4; b++) {
            int bh = 3 + b * 2;
            int bx = bars_x + b * 3;
            int by = bars_y + (10 - bh);
            if (b < tx_bars) {
              display.setColor(UIColor::primary_txt);
              display.fillRect(bx, by, 2, bh);
            } else {
              display.setColor(UIColor::primary_txt);
              display.fillRect(bx, bars_y + 9, 2, 1);
            }
          }
        } else if (entry.tx_failed) {
          // TX ping failed — draw "X"
          display.setColor(UIColor::warning_txt);
          display.setCursor(bars_x + 3, bars_y + 3);
          display.print("X");
        } else {
          // TX ping pending — draw "?"
          display.setColor(UIColor::secondary_txt);
          display.setCursor(bars_x + 3, bars_y + 3);
          display.print("?");
        }

        right_x -= 1;  // gap between TX and RX

        // Compute RX bars from entry
        int rx_bars = 0;
        float rx_snr = (float)entry.rx_snr_x4 / 4.0f;
        if (rx_snr > 10) rx_bars = 4;
        else if (rx_snr > 5) rx_bars = 3;
        else if (rx_snr > 0) rx_bars = 2;
        else if (rx_snr > -10) rx_bars = 1;

        // Draw RX bars with down-arrow (▼) on bar 0
        right_x -= bars_w;
        bars_x = right_x;
        if (rx_blink_on) {
          display.setColor(rx_recent ? UIColor::primary_txt : UIColor::secondary_txt);
          display.fillRect(bars_x, bars_y, 5, 1);
          display.fillRect(bars_x + 1, bars_y + 1, 3, 1);
          display.fillRect(bars_x + 2, bars_y + 2, 1, 1);
        }
        for (int b = 0; b < 4; b++) {
          int bh = 3 + b * 2;
          int bx = bars_x + b * 3;
          int by = bars_y + (10 - bh);
          if (b < rx_bars) {
            display.setColor(UIColor::primary_txt);
            display.fillRect(bx, by, 2, bh);
          } else {
            display.setColor(UIColor::primary_txt);
            display.fillRect(bx, bars_y + 9, 2, 1);
          }
        }

        // Gap + hex ID
        right_x -= 2;
        char hex_id[4];
        snprintf(hex_id, sizeof(hex_id), "%02X", entry.id);
        right_x -= 12;
        display.setColor(UIColor::secondary_txt);
        display.setCursor(right_x, 3);
        display.print(hex_id);

      } else if (use_live) {
        _needs_fast_refresh = true;

        // Compute RX bars from live data
        int rx_bars = 0;
        float snr = (float)_task->_last_rx_snr_x4 / 4.0f;
        if (snr > 10) rx_bars = 4;
        else if (snr > 5) rx_bars = 3;
        else if (snr > 0) rx_bars = 2;
        else if (snr > -10) rx_bars = 1;

        // Draw RX bars with down-arrow (▼)
        right_x -= bars_w;
        int bars_x = right_x;
        if (rx_blink_on) {
          display.setColor(rx_recent ? UIColor::primary_txt : UIColor::secondary_txt);
          display.fillRect(bars_x, bars_y, 5, 1);
          display.fillRect(bars_x + 1, bars_y + 1, 3, 1);
          display.fillRect(bars_x + 2, bars_y + 2, 1, 1);
        }
        for (int b = 0; b < 4; b++) {
          int bh = 3 + b * 2;
          int bx = bars_x + b * 3;
          int by = bars_y + (10 - bh);
          if (b < rx_bars) {
            display.setColor(UIColor::primary_txt);
            display.fillRect(bx, by, 2, bh);
          } else {
            display.setColor(UIColor::primary_txt);
            display.fillRect(bx, bars_y + 9, 2, 1);
          }
        }

        // Gap + hex ID (no TX section for live-only)
        right_x -= 2;
        char hex_id[4];
        snprintf(hex_id, sizeof(hex_id), "%02X", _task->_last_rx_id);
        right_x -= 12;
        display.setColor(UIColor::secondary_txt);
        display.setCursor(right_x, 3);
        display.print(hex_id);
      } else {
        // No signal data — draw empty bar stubs with horizontal dash
        right_x -= 11;
        int bars_x_start = right_x;
        display.setColor(UIColor::secondary_txt);
        // Bar stubs at base (2px wide each, spaced 3px apart)
        for (int b = 0; b < 4; b++) {
          display.fillRect(bars_x_start + b * 3, bars_y + 9, 2, 1);
        }
        // Horizontal dash across the middle
        display.fillRect(bars_x_start, bars_y + 6, 11, 1);
      }

      if (rc < 3) right_tmp[rc++] = {SB_SIGNAL, right_x, sig_start - right_x};
      right_x -= 1;
    }

    // Append right-zone slots in left-to-right order
    for (int i = rc - 1; i >= 0; i--) {
      if (_sb_count < SB_MAX_SLOTS) _sb_slots[_sb_count++] = right_tmp[i];
    }

    // === LEFT ZONE (packed from left edge) ===
    int left_x = 0;
    int left_max = right_x - 2;

    // 1. HH:MM clock
    {
      uint32_t now = _rtc->getCurrentTime();
      if (now > 1577836800) {
        int clk_x = left_x;
        uint32_t t = now + tzSecs();
        int mins = (t / 60) % 60;
        int hours = (t / 3600) % 24;
        char clk[6];
        snprintf(clk, sizeof(clk), "%02d:%02d", hours, mins);
        display.setColor(UIColor::primary_txt);
        display.setCursor(left_x, 3);
        display.print(clk);
        left_x += 5 * 6;  // 5 chars * 6px
        if (_sb_count < SB_MAX_SLOTS) _sb_slots[_sb_count++] = {SB_CLOCK, clk_x, left_x - clk_x};
      }
    }

    // 2. GPS indicator (satellite icon + sat count, or off icon when disabled)
#if ENV_INCLUDE_GPS == 1
    {
      bool gps_on = _task->getGPSState();
      int gps_x = left_x;
      if (gps_on) {
        display.setColor(UIColor::secondary_txt);
        display.drawXbm(left_x, 3, sat_icon, 8, 8);
        left_x += 9;
        LocationProvider* nmea = sensors.getLocationProvider();
        char gps_num[4];
        if (nmea == NULL || !nmea->isValid()) {
          strcpy(gps_num, "?");
        } else {
          snprintf(gps_num, sizeof(gps_num), "%ld", nmea->satellitesCount());
        }
        display.setCursor(left_x, 3);
        display.print(gps_num);
        left_x += (int)strlen(gps_num) * 6;
      } else {
        display.setColor(UIColor::secondary_txt);
        display.drawXbm(left_x, 3, gps_off_icon, 8, 8);
        left_x += 9;
      }
      if (_sb_count < SB_MAX_SLOTS) _sb_slots[_sb_count++] = {SB_GPS, gps_x, left_x - gps_x};
    }
#endif

    // 3. Envelope (always shown — unread: filled + count, read: open outline)
    {
      int msg_count = _task->getMsgCount();
      if (left_x > 0) left_x += 2;
      if (left_x + 7 <= left_max) {
        int env_x = left_x;
        if (msg_count > 0) {
          display.setColor(UIColor::title_txt);
          display.drawXbm(left_x, 5, envelope_icon, 7, 5);
          left_x += 8;
          char cnt[6];
          snprintf(cnt, sizeof(cnt), "%d", msg_count);
          if (left_x + (int)strlen(cnt) * 6 <= left_max) {
            display.setCursor(left_x, 3);
            display.print(cnt);
            left_x += (int)strlen(cnt) * 6;
          }
        } else {
          display.setColor(UIColor::secondary_txt);
          display.drawXbm(left_x, 5, envelope_read_icon, 7, 5);
          left_x += 8;
        }
        if (_sb_count < SB_MAX_SLOTS) _sb_slots[_sb_count++] = {SB_ENVELOPE, env_x, left_x - env_x};
      }
    }

    // 3b. App-sync indicator: a companion app is actively mirroring the signal table
    //     (it polled getSync within the last ~15s). Small phone glyph.
    if (_task->isAppSyncingSignals()) {
      if (left_x > 0) left_x += 2;
      if (left_x + 5 <= left_max) {
        display.setColor(UIColor::secondary_txt);
        display.fillRect(left_x,     3, 5, 1);   // phone top
        display.fillRect(left_x,    10, 5, 1);   // phone bottom
        display.fillRect(left_x,     3, 1, 8);   // phone left edge
        display.fillRect(left_x + 4, 3, 1, 8);   // phone right edge
        display.fillRect(left_x + 1, 9, 3, 1);   // button strip
        left_x += 5;
      }
    }

    // 4. Speed/compass (auto when GPS speed > 2mph)
#if ENV_INCLUDE_GPS == 1
    if (_show_speed) {
      LocationProvider* nmea = sensors.getLocationProvider();
      if (nmea != NULL && nmea->isValid()) {
        float speed_mph = nmea->getSpeed() / 1000.0f * 1.15078f;
        if (speed_mph > 2.0f) {
          static const char* hud_dirs[] = {"N","NE","E","SE","S","SW","W","NW"};
          float course_deg = nmea->getCourse() / 1000.0f;
          int di = ((int)(course_deg + 22.5f) % 360) / 45;
          if (di < 0) di = 0;
          if (di > 7) di = 7;
          char spd[14];
          snprintf(spd, sizeof(spd), "%.0f%s", speed_mph, hud_dirs[di]);
          int sw = (int)strlen(spd) * 6;
          if (left_x > 0) left_x += 2;
          if (left_x + sw <= left_max) {
            int spd_x = left_x;
            display.setColor(UIColor::primary_txt);
            display.setCursor(left_x, 3);
            display.print(spd);
            left_x += sw;
            if (_sb_count < SB_MAX_SLOTS) _sb_slots[_sb_count++] = {SB_SPEED, spd_x, left_x - spd_x};
          }
        }
      }
    }
#endif

    // Draw focus indicator when status bar is active
    if (_sb_active && _sb_count > 0) {
      if (_sb_sel >= _sb_count) _sb_sel = _sb_count - 1;
      if (_sb_sel >= 0 && _sb_sel < _sb_count) {
        display.setColor(UIColor::secondary_txt);
        display.fillRect(_sb_slots[_sb_sel].x, 13, _sb_slots[_sb_sel].w, 1);
        _needs_fast_refresh = true;
      }
    }
  }

  CayenneLPP sensors_lpp;
  int sensors_nb = 0;
  bool sensors_scroll = false;
  int sensors_scroll_offset = 0;
  int next_sensors_refresh = 0;

  void refresh_sensors() {
    if (millis() > next_sensors_refresh) {
      sensors_lpp.reset();
      sensors_nb = 0;
      sensors_lpp.addVoltage(TELEM_CHANNEL_SELF, (float)board.getBattMilliVolts() / 1000.0f);
      sensors.querySensors(0xFF, sensors_lpp);
      LPPReader reader (sensors_lpp.getBuffer(), sensors_lpp.getSize());
      uint8_t channel, type;
      while(reader.readHeader(channel, type)) {
        reader.skipData(type);
        sensors_nb ++;
      }
      sensors_scroll = sensors_nb > UI_RECENT_LIST_SIZE;
      next_sensors_refresh = millis() + (display.isEink() ? 60000 : 5000);   // preserve e-ink displays
    }
  }

  uint8_t buildUiFlags() const {
    return (_show_voltage ? 0x01 : 0) | (_show_snr ? 0x02 : 0) |
           (_show_speed ? 0x04 : 0) | (_beep_on_ble ? 0x08 : 0) |
           (_auto_tx_check ? 0 : 0x10) | ((_motion_mode_setting & 0x03) << 5);
  }

  // ---- Unified Settings model: one ordered list of section headers + items,
  //      built once and consumed by both the renderer and the input handler. ----
  enum SettingId : uint8_t {
    // Section headers (keep contiguous and first)
    SG_H_DISPLAY, SG_H_SOUND, SG_H_RADIO, SG_H_LOCATION, SG_H_CONN, SG_H_DEVICE,
    // Display
    SG_VOLTAGE, SG_SIGNAL, SG_SPEED, SG_GMT,
    // Sound
    SG_BUZZER, SG_BEEP,
    // Radio
    SG_TXPOWER, SG_FREQ, SG_SF, SG_BW, SG_CR,
    // Location
    SG_GPS, SG_MOTION,
    // Connectivity
    SG_BLE, SG_AUTOTX,
    // Device
    SG_NAME, SG_VER,
  };

  static bool settingIsHeader(uint8_t id) { return id <= SG_H_DEVICE; }
  static bool settingIsReadonly(uint8_t id) {
    return id == SG_FREQ || id == SG_SF || id == SG_BW || id == SG_CR ||
           id == SG_NAME || id == SG_VER;
  }
  static bool settingSelectable(uint8_t id) {
    return !settingIsHeader(id) && !settingIsReadonly(id);
  }

  // Fills `out` with the ordered row list (headers + items). Returns row count.
  int buildSettings(uint8_t* out) const {
    int n = 0;
    out[n++] = SG_H_DISPLAY;
    out[n++] = SG_VOLTAGE;
    out[n++] = SG_SIGNAL;
#if ENV_INCLUDE_GPS == 1
    out[n++] = SG_SPEED;
#endif
    out[n++] = SG_GMT;
    out[n++] = SG_H_SOUND;
#ifdef PIN_BUZZER
    out[n++] = SG_BUZZER;
#endif
    out[n++] = SG_BEEP;
    out[n++] = SG_H_RADIO;
    out[n++] = SG_TXPOWER;
    out[n++] = SG_FREQ;
    out[n++] = SG_SF;
    out[n++] = SG_BW;
    out[n++] = SG_CR;
#if ENV_INCLUDE_GPS == 1
    out[n++] = SG_H_LOCATION;
    out[n++] = SG_GPS;
    out[n++] = SG_MOTION;
#endif
    out[n++] = SG_H_CONN;
    out[n++] = SG_BLE;
    out[n++] = SG_AUTOTX;
    out[n++] = SG_H_DEVICE;
    out[n++] = SG_NAME;
    out[n++] = SG_VER;
    return n;
  }

  const char* settingHeaderText(uint8_t id) const {
    switch (id) {
      case SG_H_DISPLAY:  return "DISPLAY";
      case SG_H_SOUND:    return "SOUND";
      case SG_H_RADIO:    return "RADIO";
      case SG_H_LOCATION: return "LOCATION";
      case SG_H_CONN:     return "CONNECTIVITY";
      case SG_H_DEVICE:   return "DEVICE";
    }
    return "";
  }

  void formatSettingRow(uint8_t id, char* buf, size_t len) const {
    buf[0] = 0;
    switch (id) {
      case SG_VOLTAGE: snprintf(buf, len, "Battery volt [%s]", _show_voltage ? "ON" : "OFF"); break;
      case SG_SIGNAL:  snprintf(buf, len, "Signal bars [%s]", _show_snr ? "ON" : "OFF"); break;
      case SG_SPEED:   snprintf(buf, len, "Speed HUD [%s]", _show_speed ? "ON" : "OFF"); break;
      case SG_GMT:     { char tz[12]; formatTz(tz, sizeof(tz), ""); snprintf(buf, len, "GMT [%s]", tz); break; }
      case SG_BUZZER:  snprintf(buf, len, "Buzzer [%s]", _node_prefs->buzzer_quiet ? "OFF" : "ON"); break;
      case SG_BEEP:    snprintf(buf, len, "Beep w/ BLE [%s]", _beep_on_ble ? "ON" : "OFF"); break;
      case SG_TXPOWER:
        if (_radio_edit_mode) {
          if ((millis() / 400) & 1) snprintf(buf, len, "TX power [%ddBm] -/+", _radio_edit_power);
          else                      snprintf(buf, len, "TX power [   dBm] -/+");
        } else {
          snprintf(buf, len, "TX power %ddBm", _node_prefs->tx_power_dbm);
        }
        break;
      case SG_FREQ:    snprintf(buf, len, "Freq %.3f (app)", _node_prefs->freq); break;
      case SG_SF:      snprintf(buf, len, "SF %d (app)", _node_prefs->sf); break;
      case SG_BW:      snprintf(buf, len, "BW %.0f (app)", _node_prefs->bw); break;
      case SG_CR:      snprintf(buf, len, "CR %d (app)", _node_prefs->cr); break;
      case SG_GPS:     snprintf(buf, len, "GPS [%s]", _task->getGPSState() ? "ON" : "OFF"); break;
      case SG_MOTION:  { const char* mm[] = {"Off", "Auto", "Bike", "Drive"};
                         snprintf(buf, len, "Motion [%s]", mm[_motion_mode_setting & 0x03]); } break;
      case SG_BLE:     snprintf(buf, len, "Bluetooth [%s]", _task->isBluetoothEnabled() ? "ON" : "OFF"); break;
      case SG_AUTOTX:  snprintf(buf, len, "Auto TX [%s]", _auto_tx_check ? "ON" : "OFF"); break;
      case SG_NAME:    snprintf(buf, len, "%s", _node_prefs->node_name); break;
      case SG_VER:     snprintf(buf, len, "v%s", FIRMWARE_VERSION); break;
      default: break;
    }
  }

  // Snap _settings_sel onto a selectable row (skip headers / read-only info rows).
  void clampSettingsSel(const uint8_t* items, int n) {
    if (n <= 0) { _settings_sel = 0; return; }
    if (_settings_sel >= n) _settings_sel = n - 1;
    if (_settings_sel < 0) _settings_sel = 0;
    if (settingSelectable(items[_settings_sel])) return;
    for (int i = _settings_sel; i < n; i++) if (settingSelectable(items[i])) { _settings_sel = i; return; }
    for (int i = _settings_sel; i >= 0; i--) if (settingSelectable(items[i])) { _settings_sel = i; return; }
  }

  // ---- Quick-jump launcher: a flat list of all pages to jump to directly ----
  bool _launcher_active = false;
  int _launcher_sel = 0;

  // Short page title used by the launcher list (mirrors the carousel card titles).
  const char* pageTitle(uint8_t page) const {
    switch (page) {
      case HomePage::FIRST:    return "Home";
      case HomePage::MESSAGES: return "Messages";
#if MESHWX_WEATHER
      case HomePage::WEATHER:  return "Weather";
#endif
      case HomePage::PRESETS:  return "Quick Msg";
      case HomePage::TRACE:    return "Contacts";
      case HomePage::RECENT:   return "Recent";
      case HomePage::SIGNALS:  return "Signals";
      case HomePage::PACKETS:  return "Packets";
      case HomePage::RADIO:    return "Radio";
      case HomePage::NEARBY:   return "Nearby";
#if ENV_INCLUDE_GPS == 1
      case HomePage::GPS:      return "GPS";
      case HomePage::NAV:      return "Navigation";
#endif
#if UI_SENSORS_PAGE == 1
      case HomePage::SENSORS:  return "Sensors";
#endif
      case HomePage::SETTINGS: return "Settings";
      case HomePage::ADVERT:   return "Advert";
      case HomePage::SHUTDOWN: return "Hibernate";
    }
    return "?";
  }

  bool handleLauncherKey(char c) {
    const int total = HomePage::Count;
    if (_launcher_sel >= total) _launcher_sel = total - 1;
    if (_launcher_sel < 0) _launcher_sel = 0;
    if (c == KEY_UP)   { if (_launcher_sel > 0) _launcher_sel--; return true; }
    if (c == KEY_DOWN) { if (_launcher_sel < total - 1) _launcher_sel++; return true; }
    if (c == KEY_ENTER) {
      _launcher_active = false;
      _page = _launcher_sel;
      if (_page == HomePage::FIRST) {
        _page_active = false;   // Home dashboard is shown directly
      } else {
        _page_active = true;
        if (_page == HomePage::MESSAGES) {
          _msg_sel = 0xFF; _msg_sel_prev = 0xFF; _msg_scroll_px = 0; _msg_vscroll = 0;
          _msg_compose_menu = false; _msg_target_menu = false; _msg_detail = false;
        }
      }
      return true;
    }
    if (c == KEY_CANCEL || c == KEY_LEFT) { _launcher_active = false; return true; }
    return true;  // consume other keys
  }

#if MESHWX_WEATHER
  // ---- Weather page (MeshWX): four views, LEFT/RIGHT between them, ENTER asks the bot ----
  enum WeatherView : uint8_t { WXV_NOW, WXV_FORECAST, WXV_ALERTS, WXV_SETUP, WXV_COUNT };
  static const int WX_SETUP_ROWS = 7;
  static const int WX_SETUP_ACTIONS = 5;   // rows below these are information only
  static const int WX_VISIBLE = 4;

  // "12m", "3h", "2d"
  static void wxSpan(char* out, size_t n, uint32_t minutes) {
    if (minutes < 60) snprintf(out, n, "%lum", (unsigned long)minutes);
    else if (minutes < 48 * 60) snprintf(out, n, "%luh", (unsigned long)(minutes / 60));
    else snprintf(out, n, "%lud", (unsigned long)(minutes / 1440));
  }

  // A value for a row of the Now view, in a full and a short form. Rows switch to the
  // short forms in rank order (lowest first) until they fit.
  struct WxTok { char full[12]; char brief[10]; uint8_t rank; };

  static void wxTok(WxTok& t, uint8_t rank, const char* full_fmt, const char* brief_fmt, int v) {
    snprintf(t.full, sizeof(t.full), full_fmt, v);
    snprintf(t.brief, sizeof(t.brief), brief_fmt, v);
    t.rank = rank;
  }

  static void wxFitRow(char* out, size_t n, const WxTok* t, int count) {
    const int row_chars = 21;   // 128 px of the 6 px font
    out[0] = 0;
    for (int k = 0; k <= 3; k++) {
      int len = 0;
      out[0] = 0;
      for (int i = 0; i < count && len < (int)n - 1; i++) {
        const char* v = t[i].rank < k ? t[i].brief : t[i].full;
        if (v[0]) len += snprintf(out + len, n - len, "%s%s", len ? " " : "", v);
      }
      if (len <= row_chars) return;
    }
  }

  // Local "HH:MM" of a Unix-minutes time
  void wxClock(char* out, size_t n, uint32_t umin) const {
    int32_t m = (int32_t)(umin % 1440) + tzSecs() / 60;
    m = ((m % 1440) + 1440) % 1440;
    snprintf(out, n, "%02d:%02d", (int)(m / 60), (int)(m % 60));
  }

  // Local day number (days since 1970-01-01) of a Unix-minutes time
  int32_t wxLocalDay(uint32_t umin) const {
    int64_t secs = (int64_t)umin * 60 + tzSecs();
    return (int32_t)(secs >= 0 ? secs / 86400 : (secs - 86399) / 86400);
  }

  static const char* wxWeekday(int32_t day) {
    static const char* const names[7] = { "Thu", "Fri", "Sat", "Sun", "Mon", "Tue", "Wed" };  // day 0 was a Thursday
    return names[((day % 7) + 7) % 7];
  }

  // Number of positions UP/DOWN can move through in the current view.
  int wxRowCount() {
    MeshWXClient& wx = _task->_wx;
    switch (_wx_view) {
      case WXV_FORECAST: {
        const MeshWXClient::ForecastState& f = wx.forecast();
        if (!f.valid || f.fc.count <= WX_VISIBLE) return f.valid ? 1 : 0;
        return f.fc.count - WX_VISIBLE + 1;   // scroll positions
      }
      case WXV_ALERTS: {
        uint8_t idx[MeshWXClient::MAX_WARNINGS];
        return wx.listWarnings(idx, false);
      }
      case WXV_SETUP: return WX_SETUP_ROWS;
      default: return 0;
    }
  }

  // One line for the home dashboard: an alert covering us, else the weather here.
  // Returns true for an alert.
  bool wxDashLine(char* out, size_t n, bool blink = true) {
    MeshWXClient& wx = _task->_wx;
    uint8_t idx[MeshWXClient::MAX_WARNINGS];
    if (wx.listWarnings(idx, true) > 0) {
      const MeshWXClient::WarnSlot& s = wx.warnSlot(idx[0]);
      char t[12] = "";
      if (wx.timeValid() && s.expires_min > wx.nowMin()) wxSpan(t, sizeof(t), s.expires_min - wx.nowMin());
      snprintf(out, n, "%c %s %s", (_wx_blink || !blink) ? '!' : ' ', meshwx::eventShortName(s.event), t);
      return true;
    }
    const MeshWXClient::ObsState& o = wx.obs();
    if (o.valid) {
      // as many of these as fit on the row, most important first
      const meshwx::ObsStation& st = o.st;
      int len = 0;
      out[0] = 0;
      auto add = [&](const char* tok) {
        int tl = strlen(tok);
        if (tl == 0 || len + (len ? 1 : 0) + tl > 21 || len + tl + 2 > (int)n) return;
        if (len) out[len++] = ' ';
        memcpy(out + len, tok, tl);
        len += tl;
        out[len] = 0;
      };
      char part[16];
      if (st.temp_f != meshwx::TEMP_UNKNOWN) { snprintf(part, sizeof(part), "%d\xF8", st.temp_f); add(part); }
      add(meshwx::skyShort(st.sky));
      if (st.wind_mph == 0) {
        add("Calm");
      } else if (st.wind_mph != meshwx::U8_UNKNOWN) {
        if (st.gust_mph) snprintf(part, sizeof(part), "%s%ug%u", meshwx::compassLabel(st.wind_dir), st.wind_mph, st.gust_mph);
        else snprintf(part, sizeof(part), "%s%u", meshwx::compassLabel(st.wind_dir), st.wind_mph);
        add(part);
      }
      char icao[5];
      meshwx::stationIcao(st.station, icao);
      add(icao);
      return false;
    }
    const MeshWXClient::ForecastState& F = wx.forecast();
    if (F.valid && F.fc.count > 0) {
      const meshwx::ForecastPeriod& pd = F.fc.p[0];
      char hi[6] = "--", lo[6] = "--";
      if (pd.high_f != meshwx::FC_TEMP_UNKNOWN) snprintf(hi, sizeof(hi), "%d", pd.high_f);
      if (pd.low_f != meshwx::FC_TEMP_UNKNOWN) snprintf(lo, sizeof(lo), "%d", pd.low_f);
      snprintf(out, n, "Fcst %s/%s %s", hi, lo, meshwx::skyShort(pd.cond & 0x0F));
    } else {
      snprintf(out, n, "%s", wx.hasChannel() ? "Weather: no data" : "Weather: add #meshwx");
    }
    return false;
  }

  void wxRefresh() {
    switch (_task->_wx.refresh()) {
      case MeshWXClient::REFRESH_STARTED:    _task->notify(UIEventType::ack); break;
      case MeshWXClient::REFRESH_BUSY:       _task->showAlert("Already asking", 800); break;
      case MeshWXClient::REFRESH_NO_CHANNEL: _task->showAlert("Add #meshwx first", 1200); break;
      case MeshWXClient::REFRESH_NO_CLOCK:   _task->showAlert("Clock not set", 1200); break;
      case MeshWXClient::REFRESH_FRESH:      _task->showAlert("Already up to date", 1000); break;
    }
  }

  // Age of something, right-aligned on the header row
  void wxHeaderAge(DisplayDriver& display, uint32_t since_min, bool stale_marks) {
    MeshWXClient& wx = _task->_wx;
    if (!wx.timeValid()) return;
    uint32_t now = wx.nowMin();
    char t[12], buf[16];
    wxSpan(t, sizeof(t), now > since_min ? now - since_min : 0);
    snprintf(buf, sizeof(buf), stale_marks ? "old %s" : "%s ago", t);
    display.drawTextRightAlign(display.width() - 1, TOP_BAR_H, buf);
  }

  void wxEmpty(DisplayDriver& display, const char* what) {
    MeshWXClient& wx = _task->_wx;
    int cx = display.width() / 2;
    display.setColor(UIColor::title_txt);
    if (!wx.hasChannel()) {
      display.drawTextCentered(cx, TOP_BAR_H + 8, "No #meshwx channel");
      display.setColor(UIColor::secondary_txt);
      display.drawTextCentered(cx, TOP_BAR_H + 22, "Add it in Setup >");
      return;
    }
    display.drawTextCentered(cx, TOP_BAR_H + 8, what);
    display.setColor(UIColor::secondary_txt);
    display.drawTextCentered(cx, TOP_BAR_H + 22, "ENTER: ask the bot");
    if (!wx.hasLocation()) display.drawTextCentered(cx, TOP_BAR_H + 32, "(no position yet)");
  }

  void renderWxNow(DisplayDriver& display) {
    MeshWXClient& wx = _task->_wx;
    const MeshWXClient::ObsState& o = wx.obs();
    if (!o.valid) { wxEmpty(display, "No weather yet"); return; }
    const meshwx::ObsStation& s = o.st;
    char buf[40];

    // header: station, how far, how old
    char icao[5];
    meshwx::stationIcao(s.station, icao);
    float km = wx.obsDistanceKm();
    if (km >= 0) snprintf(buf, sizeof(buf), "%s %dkm", icao, (int)(km + 0.5f));
    else snprintf(buf, sizeof(buf), "%s", icao);
    display.setColor(UIColor::secondary_txt);
    display.setCursor(0, TOP_BAR_H);
    display.print(buf);
    wxHeaderAge(display, o.report_min, wx.timeValid() && wx.nowMin() > o.report_min + 120);

    // temperature, large
    display.setColor(UIColor::primary_txt);
    display.setTextSize(2);
    if (s.temp_f != meshwx::TEMP_UNKNOWN) snprintf(buf, sizeof(buf), "%d\xF8", s.temp_f);
    else snprintf(buf, sizeof(buf), "--");
    display.setCursor(0, TOP_BAR_H + 11);
    display.print(buf);
    display.setTextSize(1);

    // wind and sky beside it
    const int x = 54;
    if (s.wind_mph == meshwx::U8_UNKNOWN) snprintf(buf, sizeof(buf), "Wind --");
    else if (s.wind_mph == 0) snprintf(buf, sizeof(buf), "Calm");
    else if (s.gust_mph) snprintf(buf, sizeof(buf), "%s %ug%u", meshwx::compassLabel(s.wind_dir), s.wind_mph, s.gust_mph);
    else snprintf(buf, sizeof(buf), "%s %umph", meshwx::compassLabel(s.wind_dir), s.wind_mph);
    display.drawTextEllipsized(x, TOP_BAR_H + 11, display.width() - x, buf);
    display.drawTextEllipsized(x, TOP_BAR_H + 20, display.width() - x, meshwx::skyLabel(s.sky));

    // feels-like, humidity, dewpoint, pressure, visibility: two rows of 21 characters,
    // each value in its full form ("Dew 72") unless the row needs short ones ("Dp72")
    WxTok t[3];
    int nt = 0;
    bool feels = s.feels_delta_f != 0 && s.temp_f != meshwx::TEMP_UNKNOWN;
    if (feels) wxTok(t[nt++], 1, "Feels %d", "FL%d", s.temp_f + s.feels_delta_f);
    if (s.humidity != meshwx::U8_UNKNOWN) wxTok(t[nt++], 0, "RH %d%%", "RH%d%%", s.humidity);
    if (!feels && s.dewpoint_f != meshwx::TEMP_UNKNOWN) wxTok(t[nt++], 1, "Dew %d", "Dp%d", s.dewpoint_f);
    wxFitRow(buf, sizeof(buf), t, nt);
    display.setColor(UIColor::secondary_txt);
    display.drawTextEllipsized(0, TOP_BAR_H + 30, display.width(), buf);

    nt = 0;
    if (feels && s.dewpoint_f != meshwx::TEMP_UNKNOWN) wxTok(t[nt++], 1, "Dew %d", "Dp%d", s.dewpoint_f);
    if (s.pressure != meshwx::U8_UNKNOWN) {
      int hund = 2900 + s.pressure;   // inHg x 100
      WxTok& pt = t[nt++];
      snprintf(pt.full, sizeof(pt.full), "%d.%02din", hund / 100, hund % 100);
      snprintf(pt.brief, sizeof(pt.brief), "%d.%02d", hund / 100, hund % 100);
      pt.rank = 0;
    }
    if (s.vis_mi == 0) {
      WxTok& vt = t[nt++];
      snprintf(vt.full, sizeof(vt.full), "Vis <1mi");
      snprintf(vt.brief, sizeof(vt.brief), "V<1mi");
      vt.rank = 2;
    } else if (s.vis_mi != meshwx::U8_UNKNOWN) {
      wxTok(t[nt++], 2, "Vis %dmi", "V%dmi", s.vis_mi);
    }
    wxFitRow(buf, sizeof(buf), t, nt);
    display.drawTextEllipsized(0, TOP_BAR_H + 40, display.width(), buf);
  }

  void renderWxForecast(DisplayDriver& display) {
    MeshWXClient& wx = _task->_wx;
    const MeshWXClient::ForecastState& F = wx.forecast();
    if (!F.valid) { wxEmpty(display, "No forecast yet"); return; }
    const meshwx::Forecast& f = F.fc;
    char buf[40];

    float km = wx.forecastDistanceKm();
    if (km >= 0) snprintf(buf, sizeof(buf), "Forecast %dkm", (int)(km + 0.5f));
    else snprintf(buf, sizeof(buf), "Forecast");
    display.setColor(UIColor::secondary_txt);
    display.setCursor(0, TOP_BAR_H);
    display.print(buf);
    wxHeaderAge(display, f.issued_min, wx.timeValid() && wx.nowMin() > f.issued_min + 12 * 60);

    // This bot sends whole days. A later one may send day and night periods (odd
    // `first`, or one temperature always missing): then show one period per row.
    bool half = (f.first & 1) != 0;
    if (!half && f.count >= 3) {   // two entries can both be window edges
      half = true;
      for (int i = 0; i < f.count && half; i++) {
        bool one_missing = (f.p[i].high_f == meshwx::FC_TEMP_UNKNOWN) != (f.p[i].low_f == meshwx::FC_TEMP_UNKNOWN);
        if (!one_missing) half = false;
      }
    }

    int max_sel = f.count > WX_VISIBLE ? f.count - WX_VISIBLE : 0;
    if (_wx_sel > max_sel) _wx_sel = max_sel;
    int32_t day0 = wxLocalDay(f.issued_min);
    int32_t today = wx.timeValid() ? wxLocalDay(wx.nowMin()) : -1;
    for (int r = 0; r < WX_VISIBLE && _wx_sel + r < f.count; r++) {
      int i = _wx_sel + r;
      const meshwx::ForecastPeriod& pd = f.p[i];
      int id = half ? f.first + i : f.first + 2 * i;   // half-day period id
      int32_t day = day0 + id / 2;
      const char* dname = day == today ? "Tdy" : wxWeekday(day);

      char temps[12];
      if (half) {
        int8_t v = pd.high_f != meshwx::FC_TEMP_UNKNOWN ? pd.high_f : pd.low_f;
        const char* hl = (id & 1) ? "Lo" : "Hi";
        if (v == meshwx::FC_TEMP_UNKNOWN) snprintf(temps, sizeof(temps), "%s  --", hl);
        else snprintf(temps, sizeof(temps), "%s %3d", hl, v);
      } else {
        char hi[6], lo[6];
        if (pd.high_f == meshwx::FC_TEMP_UNKNOWN) snprintf(hi, sizeof(hi), "--"); else snprintf(hi, sizeof(hi), "%d", pd.high_f);
        if (pd.low_f == meshwx::FC_TEMP_UNKNOWN) snprintf(lo, sizeof(lo), "--"); else snprintf(lo, sizeof(lo), "%d", pd.low_f);
        snprintf(temps, sizeof(temps), "%3s/%-3s", hi, lo);
      }
      char pop[6] = "";
      if (pd.pop != meshwx::U8_UNKNOWN) snprintf(pop, sizeof(pop), "%u%%", pd.pop);
      const char* cond = (pd.cond & 0x10) ? "Tstm" : (pd.cond & 0x20) ? "Wntr" : (pd.cond & 0x40) ? "Wind"
                       : (pd.cond & 0x80) ? "Fog" : meshwx::skyShort(pd.cond & 0x0F);
      snprintf(buf, sizeof(buf), "%s %s %4s %s", dname, temps, pop, cond);
      display.setColor(UIColor::primary_txt);
      display.drawTextEllipsized(0, TOP_BAR_H + 10 + r * 10, display.width(), buf);
    }
  }

  void renderWxAlerts(DisplayDriver& display) {
    MeshWXClient& wx = _task->_wx;
    uint8_t idx[MeshWXClient::MAX_WARNINGS];
    int n = wx.listWarnings(idx, false);
    int mine = 0;
    for (int i = 0; i < n; i++) if (wx.warnSlot(idx[i]).affects) mine++;
    char buf[40], t[12];

    display.setColor(UIColor::secondary_txt);
    if (mine) snprintf(buf, sizeof(buf), "Alerts: %d here", mine);
    else snprintf(buf, sizeof(buf), "Alerts");
    display.setCursor(0, TOP_BAR_H);
    display.print(buf);
    if (n > mine) {
      snprintf(buf, sizeof(buf), "+%d near", n - mine);
      display.drawTextRightAlign(display.width() - 1, TOP_BAR_H, buf);
    }

    if (n == 0) {
      int cx = display.width() / 2;
      display.setColor(UIColor::title_txt);
      display.drawTextCentered(cx, TOP_BAR_H + 14, "No alerts");
      display.setColor(UIColor::secondary_txt);
      unsigned long ms = wx.lastWarnRefreshMs();
      if (ms) {
        wxSpan(t, sizeof(t), (millis() - ms) / 60000);
        snprintf(buf, sizeof(buf), "checked %s ago", t);
      } else {
        snprintf(buf, sizeof(buf), "ENTER: ask the bot");
      }
      display.drawTextCentered(cx, TOP_BAR_H + 28, buf);
      return;
    }

    if (_wx_sel >= n) _wx_sel = n - 1;
    int scroll = _wx_sel >= WX_VISIBLE ? _wx_sel - WX_VISIBLE + 1 : 0;
    bool blink_on = _wx_blink;
    for (int r = 0; r < WX_VISIBLE && scroll + r < n; r++) {
      int i = scroll + r;
      const MeshWXClient::WarnSlot& s = wx.warnSlot(idx[i]);
      int y = TOP_BAR_H + 10 + r * 10;
      bool selected = i == _wx_sel && !_sb_active;
      display.setColor(selected ? UIColor::title_txt : (s.affects ? UIColor::primary_txt : UIColor::secondary_txt));
      if (selected) { display.setCursor(0, y); display.print(">"); }
      if (s.affects) {
        // a warning over us blinks; a watch or advisory over us is marked steadily
        bool is_warning = meshwx::eventSignificance(s.event) == 'W';
        if (is_warning) _needs_fast_refresh = true;
        if (!is_warning || blink_on) { display.setCursor(6, y); display.print("!"); }
      }
      t[0] = 0;
      if (wx.timeValid() && s.expires_min > wx.nowMin()) wxSpan(t, sizeof(t), s.expires_min - wx.nowMin());
      int tw = display.getTextWidth(t);
      display.drawTextEllipsized(12, y, display.width() - 12 - tw - 4, meshwx::eventShortName(s.event));
      display.drawTextRightAlign(display.width() - 1, y, t);
    }
  }

  void renderWxAlertDetail(DisplayDriver& display) {
    static meshwx::Warning w;   // too big for the stack
    MeshWXClient& wx = _task->_wx;
    const MeshWXClient::WarnSlot& s = wx.warnSlot(_wx_detail_slot);
    if (s.event != _wx_detail_event || s.office != _wx_detail_office || s.etn != _wx_detail_etn ||
        !wx.decodeWarnSlot(_wx_detail_slot, w)) {   // it ended, or its slot went to another one
      _wx_detail = false;
      return;
    }
    char buf[48], t[12], c[8];
    bool tv = wx.timeValid();
    uint32_t now = wx.nowMin();
    int y = TOP_BAR_H;

    display.setColor(UIColor::title_txt);
    display.drawTextEllipsized(0, y, display.width(), meshwx::eventShortName(s.event));
    y += 10;

    if (tv && w.begins_min > now) {   // a watch issued ahead of time
      wxClock(c, sizeof(c), w.begins_min);
      wxSpan(t, sizeof(t), w.begins_min - now);
      snprintf(buf, sizeof(buf), "From %s (in %s)", c, t);
    } else {
      wxClock(c, sizeof(c), s.expires_min);
      if (tv && s.expires_min > now) {
        wxSpan(t, sizeof(t), s.expires_min - now);
        snprintf(buf, sizeof(buf), "Until %s (%s)", c, t);
      } else {
        snprintf(buf, sizeof(buf), "Until %s", c);
      }
    }
    display.setColor(UIColor::primary_txt);
    display.drawTextEllipsized(0, y, display.width(), buf);
    y += 10;

    if (w.issued_min) {
      wxClock(c, sizeof(c), w.issued_min);
      snprintf(buf, sizeof(buf), "Issued %s by %s", c, meshwx::officeCode(s.office));
    } else {
      snprintf(buf, sizeof(buf), "Issued by %s", meshwx::officeCode(s.office));
    }
    display.setColor(UIColor::secondary_txt);
    display.drawTextEllipsized(0, y, display.width(), buf);
    y += 10;

    static const char* const tornado[4] = { "", "Tornado possible", "Tornado: radar", "TORNADO SEEN" };
    static const char* const damage[4] = { "", "Considerable dmg", "CATASTROPHIC", "" };
    int p = 0;
    buf[0] = 0;
    if (w.tornadoTag()) p += snprintf(buf + p, sizeof(buf) - p, "%s ", tornado[w.tornadoTag()]);
    if (w.floodDamageTag()) p += snprintf(buf + p, sizeof(buf) - p, "%s ", damage[w.floodDamageTag()]);
    if (w.hail_qin) p += snprintf(buf + p, sizeof(buf) - p, "Hail %.2fin ", w.hail_qin / 4.0f);
    if (w.wind_mph) snprintf(buf + p, sizeof(buf) - p, "%umph", w.wind_mph);
    display.setColor(UIColor::primary_txt);
    display.drawTextEllipsized(0, y, display.width(), buf);
    y += 10;

    if (s.affects) snprintf(buf, sizeof(buf), "%s", w.poly_n >= 3 ? "You are inside it" : "Covers your area");
    else snprintf(buf, sizeof(buf), "%s", s.via_request ? "Near you" : "In the bot's area");
    display.setColor(s.affects ? UIColor::title_txt : UIColor::secondary_txt);
    display.drawTextEllipsized(0, y, display.width(), buf);
  }

  void wxSetupRow(int i, char* buf, size_t n) {
    MeshWXClient& wx = _task->_wx;
    char b[16], icao[5] = "";
    switch (i) {
      case 0:
        snprintf(buf, n, "Location: %s", wx.fixedStation() ? "Station" : "GPS");
        break;
      case 1:
        if (wx.fixedStation()) {
          meshwx::stationIcao(wx.pickedStation(), icao);
          snprintf(buf, n, "Station: %s", icao);
        } else if (wx.nearestStationIdx() >= 0) {
          meshwx::stationIcao((uint16_t)wx.nearestStationIdx(), icao);
          snprintf(buf, n, "Station: auto %s", icao);
        } else {
          snprintf(buf, n, "Station: pick...");
        }
        break;
      case 2:
        if (wx.botPref() != meshwx::BOT_ANY) {
          wx.botLabel(wx.botPref(), b, sizeof(b));
          snprintf(buf, n, "Bot: %s", b);
        } else if (wx.activeBot() != meshwx::BOT_ANY) {
          wx.botLabel(wx.activeBot(), b, sizeof(b));
          snprintf(buf, n, "Bot: Auto (%s)", b);
        } else {
          snprintf(buf, n, "Bot: Auto (none yet)");
        }
        break;
      case 3: {
        static const char* const modes[3] = { "Off", "Warnings", "Warn+Watch" };
        snprintf(buf, n, "Alerts: %s", modes[wx.alertsPref() % 3]);
      } break;
      case 4:
        snprintf(buf, n, "%s", wx.hasChannel() ? "#meshwx: joined" : "#meshwx: ENTER=add");
        break;
      case 5:
        if (wx.hasLocation()) {
          const char* src = wx.fixedStation() ? "Stn" : wx.locationFromGps() ? "GPS" : "Pos";
          snprintf(buf, n, "%s %.2f,%.2f", src, wx.lat(), wx.lon());
        } else {
          snprintf(buf, n, "Pos: none yet");
        }
        break;
      case 6: {
        char z[7] = "", c[7] = "";
        if (wx.zoneCount()) meshwx::formatUgc(wx.zone(0), z);
        if (wx.countyCount()) meshwx::formatUgc(wx.county(0), c);
        if (z[0] || c[0]) snprintf(buf, n, "Area %s %s", z, c);
        else snprintf(buf, n, "Area: unknown");
      } break;
      default:
        buf[0] = 0;
    }
  }

  // ---- station picker: the code is always a real station, because each letter only
  //      cycles through the letters some station has there after the ones before it ----
  void wxPickOpen() {
    MeshWXClient& wx = _task->_wx;
    int idx = wx.fixedStation() ? (int)wx.pickedStation() : wx.nearestStationIdx();
    if (idx < 0 && wx.pickedStation() < meshwx::STATION_COUNT) idx = wx.pickedStation();
    if (idx < 0) idx = 0;
    meshwx::stationIcao((uint16_t)idx, _wx_code);
    _wx_pos = 1;   // most codes in the table start with K
    _wx_pick = true;
  }

  // After letter `from - 1` changed, keep the rest of the code a real station.
  void wxPickFix(int from) {
    char opts[40];
    for (int q = from; q < 4; q++) {
      if (q > 0 && _wx_code[q - 1] == 0) { _wx_code[q] = 0; continue; }
      int n = meshwx::stationNextChars(_wx_code, q, opts, sizeof(opts));
      if (n == 0) { _wx_code[q] = 0; continue; }
      if (memchr(opts, _wx_code[q], n) == NULL) _wx_code[q] = opts[0];
    }
    _wx_code[4] = 0;
  }

  void wxPickStep(int dir) {
    char opts[40];
    int n = meshwx::stationNextChars(_wx_code, _wx_pos, opts, sizeof(opts));
    if (n <= 1) return;
    int k = 0;
    while (k < n && opts[k] != _wx_code[_wx_pos]) k++;
    k = (k >= n) ? 0 : (k + dir + n) % n;
    _wx_code[_wx_pos] = opts[k];
    wxPickFix(_wx_pos + 1);
  }

  bool handleWxPickKey(char c) {
    if (c == KEY_UP) wxPickStep(1);
    else if (c == KEY_DOWN) wxPickStep(-1);
    else if (c == KEY_LEFT) { if (_wx_pos > 0) _wx_pos--; }
    else if (c == KEY_RIGHT) { if (_wx_pos < 3 && _wx_code[_wx_pos + 1] != 0) _wx_pos++; }
    else if (c == KEY_CANCEL) _wx_pick = false;
    else if (c == KEY_ENTER) {
      int idx = meshwx::findStation(_wx_code);
      if (idx >= 0) {
        _task->_wx.pickStation((uint16_t)idx);
        char a[24];
        snprintf(a, sizeof(a), "Station: %s", _wx_code);
        _task->showAlert(a, 1000);
      }
      _wx_pick = false;
    }
    return true;
  }

  void renderWxPicker(DisplayDriver& display) {
    char buf[24];
    display.setColor(UIColor::secondary_txt);
    display.setCursor(0, TOP_BAR_H);
    display.print("Pick a station");
    // how far it is from where the GPS (or saved position) puts us
    int idx = meshwx::findStation(_wx_code);
    float slat, slon;
    if (idx >= 0 && (sensors.node_lat != 0 || sensors.node_lon != 0) && meshwx::stationPos(idx, slat, slon)) {
      float km = meshwx::distanceKm((float)sensors.node_lat, (float)sensors.node_lon, slat, slon);
      snprintf(buf, sizeof(buf), "%dkm", (int)(km + 0.5f));
      display.drawTextRightAlign(display.width() - 1, TOP_BAR_H, buf);
    }

    // the code, large, the letter being changed underlined
    const int pitch = 18;
    int x0 = (display.width() - 4 * pitch) / 2 + 3;
    display.setColor(UIColor::primary_txt);
    display.setTextSize(2);
    for (int i = 0; i < 4; i++) {
      char ch[2] = { _wx_code[i] ? _wx_code[i] : ' ', 0 };
      display.setCursor(x0 + i * pitch, TOP_BAR_H + 12);
      display.print(ch);
    }
    display.setTextSize(1);
    display.fillRect(x0 + _wx_pos * pitch, TOP_BAR_H + 29, 11, 2);

    int cx = display.width() / 2;
    display.setColor(UIColor::secondary_txt);
    display.drawTextCentered(cx, TOP_BAR_H + 33, "^v letter  <> move");
    display.drawTextCentered(cx, TOP_BAR_H + 42, "ENTER use BACK quit");
  }

  void renderWxSetup(DisplayDriver& display) {
    char buf[40];
    display.setColor(UIColor::secondary_txt);
    display.setCursor(0, TOP_BAR_H);
    display.print("Setup");
    if (_wx_sel >= WX_SETUP_ROWS) _wx_sel = WX_SETUP_ROWS - 1;
    int scroll = _wx_sel >= WX_VISIBLE ? _wx_sel - WX_VISIBLE + 1 : 0;
    for (int r = 0; r < WX_VISIBLE && scroll + r < WX_SETUP_ROWS; r++) {
      int i = scroll + r;
      int y = TOP_BAR_H + 10 + r * 10;
      bool selected = i == _wx_sel && !_sb_active;
      display.setColor(selected ? UIColor::title_txt : (i < WX_SETUP_ACTIONS ? UIColor::primary_txt : UIColor::secondary_txt));
      if (selected) { display.setCursor(0, y); display.print(">"); }
      wxSetupRow(i, buf, sizeof(buf));
      display.drawTextEllipsized(8, y, display.width() - 8, buf);
    }
  }

  void renderWeather(DisplayDriver& display) {
    MeshWXClient& wx = _task->_wx;
    display.setTextSize(1);
    if (_wx_pick) { renderWxPicker(display); return; }
    if (_wx_detail) { renderWxAlertDetail(display); return; }

    switch (_wx_view) {
      case WXV_NOW:      renderWxNow(display); break;
      case WXV_FORECAST: renderWxForecast(display); break;
      case WXV_ALERTS:   renderWxAlerts(display); break;
      default:           renderWxSetup(display); break;
    }

    if (wx.busy()) {   // request progress takes the bottom row
      char buf[32];
      wx.progress(buf, sizeof(buf));
      display.setColor(UIColor::window_bkg);
      display.fillRect(0, TOP_BAR_H + 39, display.width(), 11);
      display.setColor(UIColor::title_txt);
      display.drawTextEllipsized(0, TOP_BAR_H + 40, display.width(), buf);
      _needs_fast_refresh = true;
    }

    // which of the four views this is: a short bar under the bottom row
    int seg = display.width() / WXV_COUNT;
    display.setColor(UIColor::secondary_txt);
    display.fillRect(_wx_view * seg + 2, display.height() - 1, seg - 4, 1);
  }

  bool handleWeatherKey(char c) {
    MeshWXClient& wx = _task->_wx;
    if (_wx_pick) return handleWxPickKey(c);
    if (_wx_detail) {
      if (c == KEY_CANCEL || c == KEY_ENTER) _wx_detail = false;
      return true;
    }
    if (c == KEY_CANCEL) {
      _page_active = false;
      return true;
    }
    if (c == KEY_LEFT || c == KEY_RIGHT) {
      _wx_view = (_wx_view + (c == KEY_RIGHT ? 1 : WXV_COUNT - 1)) % WXV_COUNT;
      _wx_sel = 0;
      return true;
    }
    if (c == KEY_UP) {
      if (_wx_sel > 0) _wx_sel--;
      else enterStatusBar();
      return true;
    }
    if (c == KEY_DOWN) {
      if (_wx_sel + 1 < wxRowCount()) _wx_sel++;
      else enterStatusBar();
      return true;
    }
    if (c == KEY_ENTER) {
      if (_wx_view == WXV_ALERTS) {
        uint8_t idx[MeshWXClient::MAX_WARNINGS];
        int n = wx.listWarnings(idx, false);
        if (n > 0) {
          if (_wx_sel >= n) _wx_sel = n - 1;
          const MeshWXClient::WarnSlot& ws = wx.warnSlot(idx[_wx_sel]);
          _wx_detail_slot = idx[_wx_sel];
          _wx_detail_event = ws.event;
          _wx_detail_office = ws.office;
          _wx_detail_etn = ws.etn;
          _wx_detail = true;
          return true;
        }
      } else if (_wx_view == WXV_SETUP) {
        switch (_wx_sel) {
          case 0:   // GPS <-> the picked station (pick one first if there is none)
            if (wx.fixedStation()) {
              wx.setFixedStation(false);
              _task->showAlert("Following GPS", 1000);
            } else if (wx.pickedStation() < meshwx::STATION_COUNT) {
              wx.setFixedStation(true);
              char icao[5], a[24];
              meshwx::stationIcao(wx.pickedStation(), icao);
              snprintf(a, sizeof(a), "Station: %s", icao);
              _task->showAlert(a, 1000);
            } else {
              wxPickOpen();
            }
            break;
          case 1: wxPickOpen(); break;
          case 2: wx.cycleBotPref(); break;
          case 3: wx.cycleAlertsPref(); break;
          case 4:
            if (!wx.hasChannel()) _task->showAlert(wx.addChannel() ? "#meshwx added" : "No free channel", 1200);
            break;
          default: break;
        }
        return true;
      }
      wxRefresh();
      return true;
    }
    return true;
  }
#endif

public:
  HomeScreen(UITask* task, mesh::RTCClock* rtc, SensorManager* sensors, NodePrefs* node_prefs)
     : _task(task), _rtc(rtc), _sensors(sensors), _node_prefs(node_prefs), _page(0),
       _preset_sel(0), _msg_sel(0xFF), _msg_sel_prev(0xFF), _msg_scroll_px(0),
       _msg_detail(false), _msg_detail_scroll(0), _msg_reply_menu(false), _msg_reply_sel(0), _shutdown_init(false), _show_voltage(node_prefs->ui_flags & 0x01), _show_speed(node_prefs->ui_flags & 0x04),
       _show_snr(node_prefs->ui_flags & 0x02), _beep_on_ble(node_prefs->ui_flags & 0x08), _auto_tx_check(!(node_prefs->ui_flags & 0x10)), _motion_mode_setting((node_prefs->ui_flags >> 5) & 0x03), _pkt_sel(0), _pkt_detail(false), _pkt_detail_scroll(0), _path_sel(-1), _max_speed(0), _odometer(0), _odo_last(0), _odo_last_lat(0), _odo_last_lon(0), _nav_screen_lock(false), _nav_has_waypoint(false),
       _page_active(false), _settings_sel(0), _radio_edit_mode(false), _radio_edit_power(0), _ct_filter(0), _msg_vscroll(0), _msg_filter(0), _msg_filter_count(0), _msg_compose_menu(false), _msg_compose_sel(0), _msg_target_menu(false), _msg_target_sel(0),
       _preset_target_choosing(false), _preset_target_sel(0), _preset_edit_mode(false), _preset_edit_sel(0),
       _ct_sel(0), _ct_count(0), _ct_action(false), _ct_action_sel(0), _ct_action_count(0), _ct_detail_scroll(0),
       _ct_path_pending(false), _ct_path_found(false),
       _ct_telem_pending(false), _ct_telem_done(false),
       _ct_status_pending(false), _ct_status_done(false),
       _ct_ping_pending(false), _ct_ping_done(false),
       _ct_gps_pending(false), _ct_gps_done(false), _ct_gps_no_fix(false),
       _scan_count(0), _scan_active(false), _scan_timeout(0), _scan_tag(0),
       _scan_sel(0), _scan_action(false), _scan_action_sel(0), _scan_action_count(0), _scan_detail_scroll(0),
       _sig_sel(0), _sig_action(false), _sig_action_sel(0), _sig_detail_scroll(0),
       _sb_count(0), _sb_active(false), _sb_sel(0), _sb_prev_page(0), _sb_prev_active(false), _sb_return(false),
       sensors_lpp(200) { memset(_ct_cache, 0, sizeof(_ct_cache)); memset(_scan_results, 0, sizeof(_scan_results)); }

  bool isUserBusy() const {
    return _page_active || _msg_detail || _msg_compose_menu || _msg_target_menu || _pkt_detail || _ct_action || _ct_path_pending || _ct_telem_pending ||
           _ct_telem_done || _ct_status_pending || _ct_status_done ||
           _ct_ping_pending || _ct_ping_done ||
           _ct_gps_pending || _ct_gps_done || _ct_gps_no_fix ||
           _preset_target_choosing || _preset_edit_mode || _scan_action || _sig_action || _wx_detail || _wx_pick;
  }

  bool isInSubState() const {
    return _msg_detail || _msg_compose_menu || _msg_target_menu || _msg_reply_menu ||
           _pkt_detail || _ct_action || _ct_path_pending || _ct_telem_pending ||
           _ct_telem_done || _ct_status_pending || _ct_status_done ||
           _ct_ping_pending || _ct_ping_done ||
           _ct_gps_pending || _ct_gps_done || _ct_gps_no_fix ||
           _preset_target_choosing || _preset_edit_mode || _scan_action || _sig_action || _wx_detail || _wx_pick || _radio_edit_mode;
  }

  void enterStatusBar() {
    if (isInSubState()) return;
    _sb_prev_page = _page;
    _sb_prev_active = _page_active;
    _sb_return = false;  // clear: new SB session starts from current location
    _sb_active = true;
    _sb_sel = 0;
  }

  void resetSelToFirst() {
    switch ((HomePage)_page) {
      case MESSAGES: _msg_sel = 0; break;
      case SIGNALS: _sig_sel = 0; break;
      case SETTINGS: _settings_sel = 0; break;
      case PRESETS: _preset_sel = 0; break;
      case TRACE: _ct_sel = 0; break;
      case PACKETS: _pkt_sel = 0; break;
      case NEARBY: _scan_sel = 0; break;
#if MESHWX_WEATHER
      case WEATHER: _wx_sel = 0; break;
#endif
      default: break;
    }
  }

  void resetSelToLast() {
    switch ((HomePage)_page) {
      case MESSAGES: { int ft = countFilteredMsgs(); _msg_sel = ft > 0 ? ft - 1 : 0; } break;
      case SIGNALS: _sig_sel = _task->_signal_count > 0 ? _task->_signal_count - 1 : 0; break;
      case SETTINGS: _settings_sel = countSettings() - 1; break;
      case PRESETS: _preset_sel = PRESET_MSG_COUNT + 5; break;
      case TRACE: _ct_sel = _ct_count > 0 ? _ct_count - 1 : 0; break;
      case PACKETS: _pkt_sel = _task->_pkt_log_count > 0 ? _task->_pkt_log_count - 1 : 0; break;
      case NEARBY: _scan_sel = _scan_count > 0 ? _scan_count - 1 : 0; break;
#if MESHWX_WEATHER
      case WEATHER: { int r = wxRowCount(); _wx_sel = r > 0 ? r - 1 : 0; } break;
#endif
      default: break;
    }
  }

  int countSettings() const {
    uint8_t items[32];
    return buildSettings(items);   // total rows incl. headers; clampSettingsSel snaps to a selectable
  }

  bool handleStatusBarKey(char c) {
    if (c == KEY_LEFT) {
      _sb_sel = _sb_sel > 0 ? _sb_sel - 1 : _sb_count - 1;
      return true;
    }
    if (c == KEY_RIGHT) {
      _sb_sel = _sb_sel < _sb_count - 1 ? _sb_sel + 1 : 0;
      return true;
    }
    if (c == KEY_DOWN) {
      _sb_active = false;
      if (_page_active) resetSelToFirst();
      return true;
    }
    if (c == KEY_UP) {
      _sb_active = false;
      if (_page_active) resetSelToLast();
      return true;
    }
    if (c == KEY_CANCEL) {
      _sb_active = false;
      return true;
    }
    if (c == KEY_ENTER) {
      activateStatusBarItem();
      return true;
    }
    return true;  // consume all keys while in status bar
  }

  void activateStatusBarItem() {
    if (_sb_sel < 0 || _sb_sel >= _sb_count) return;
    StatusBarItem type = _sb_slots[_sb_sel].type;
    _sb_active = false;

    switch (type) {
      case SB_CLOCK:    _page = HomePage::SETTINGS; _page_active = true; _settings_sel = 0; _sb_return = true; break;
      case SB_GPS:
        _task->toggleGPS();
        _sb_active = true;  // stay in status bar so user sees change
        break;
      case SB_ENVELOPE: _page = HomePage::MESSAGES; _page_active = true; _msg_sel = 0xFF; _sb_return = true; break;
      case SB_SPEED:    _page = HomePage::NAV; _page_active = true; _sb_return = true; break;
      case SB_SIGNAL:   _page = HomePage::SIGNALS; _page_active = true; _sig_sel = 0; _sb_return = true; break;
      case SB_MUTE:
        _task->toggleBuzzer();
        _sb_active = true;  // stay in status bar so user sees change
        break;
      case SB_BATTERY:
        _show_voltage = !_show_voltage;
        _node_prefs->ui_flags = buildUiFlags();
        the_mesh.savePrefs();
        _sb_active = true;  // stay in status bar
        break;
    }
  }

  void poll() override {
    if (_shutdown_init && !_task->isButtonPressed()) {  // must wait for USR button to be released
      _task->shutdown();
    }
  }

  // Simulate word wrapping to count lines (matches drawStringMaxWidth behavior)
  int getTextLines(DisplayDriver& display, const char* str, int max_width) {
    if (max_width <= 0 || !str || !str[0]) return 1;
    int lines = 1;
    int lineWidth = 0;
    const char* p = str;
    while (*p) {
      // Find next word: advance past non-break chars, then include the break char
      const char* wEnd = p;
      while (*wEnd && *wEnd != ' ' && *wEnd != '-' && *wEnd != '/') wEnd++;
      if (*wEnd) wEnd++; // include the space/dash/slash
      // Measure this word segment
      char word[80];
      int wLen = wEnd - p;
      if (wLen >= (int)sizeof(word)) wLen = sizeof(word) - 1;
      memcpy(word, p, wLen);
      word[wLen] = 0;
      int wWidth = display.getTextWidth(word);
      if (lineWidth + wWidth >= max_width && lineWidth > 0) {
        lines++;
        lineWidth = wWidth;
      } else {
        lineWidth += wWidth;
      }
      p = wEnd;
    }
    return lines;
  }

  int render(DisplayDriver& display) override {
    display.setColor(UIColor::title_bkg);
    display.fillRect(0, 0, display.width(), 12);
    char tmp[80];
    _needs_fast_refresh = false;
    _wx_blink = !_wx_blink;
    display.setTextSize(1);
    display.setColor(UIColor::primary_txt);

    // === TOP BAR (always visible) ===
    renderStatusBar(display);

    if (_launcher_active) {
      // === QUICK-JUMP LAUNCHER ===
      display.setColor(UIColor::title_txt);
      display.drawTextCentered(display.width() / 2, TOP_BAR_H, "-- Go to --");
      const int total = HomePage::Count;
      if (_launcher_sel >= total) _launcher_sel = total - 1;
      if (_launcher_sel < 0) _launcher_sel = 0;
      const int visible = 4;
      int scroll = (_launcher_sel >= visible) ? (_launcher_sel - visible + 1) : 0;
      if (scroll > total - visible) scroll = (total > visible) ? total - visible : 0;
      if (scroll < 0) scroll = 0;
      int y = TOP_BAR_H + 10;
      for (int i = scroll; i < scroll + visible && i < total; i++, y += 10) {
        bool selected = (i == _launcher_sel);
        display.setColor(selected ? UIColor::title_txt : UIColor::secondary_txt);
        if (selected) { display.setCursor(0, y); display.print(">"); }
        display.drawTextEllipsized(10, y, display.width() - 10, pageTitle((uint8_t)i));
      }
      return 5000;
    }

    if (!_page_active && _page == HomePage::FIRST) {
      // === HOME DASHBOARD (shown directly in carousel, no click needed) ===
      display.setTextSize(1);
      int cx = display.width() / 2;

      // Row 1: Node name (the only place the name is shown)
      display.setColor(UIColor::title_txt);
      display.drawTextCentered(cx, TOP_BAR_H + 0, _node_prefs->node_name);

      // Row 2: Full date and time
      {
        uint32_t now = _rtc->getCurrentTime();
        if (now > 1577836800) { // after 2020-01-01
          uint32_t t = now + tzSecs();
          int mins = (t / 60) % 60;
          int hours = (t / 3600) % 24;
          uint32_t d = t / 86400;
          int year = 1970;
          while (true) {
            int ydays = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ? 366 : 365;
            if ((int)d < ydays) break;
            d -= ydays; year++;
          }
          static const int mdays[] = {31,28,31,30,31,30,31,31,30,31,30,31};
          static const char* mnames[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
          bool leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
          int month = 0;
          for (month = 0; month < 12; month++) {
            int md = mdays[month] + ((month == 1 && leap) ? 1 : 0);
            if ((int)d < md) break;
            d -= md;
          }
          int day = (int)d + 1;
          snprintf(tmp, sizeof(tmp), "%02d-%s-%d %02d:%02d", day, mnames[month], year, hours, mins);
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(cx, TOP_BAR_H + 10, tmp);
        } else {
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(cx, TOP_BAR_H + 10, "No time set");
        }
      }

      // Row 3: battery and unread messages
      {
        uint16_t mv = _task->getBattMilliVoltsAvg();
        int pct = lipoBattPercent(mv);   // LiPo curve, not a linear map
        snprintf(tmp, sizeof(tmp), "%.2fV %d%%  Msg:%d", (float)mv / 1000.0f, pct, _task->getMsgCount());
        display.setColor(UIColor::primary_txt);
        display.drawTextCentered(cx, TOP_BAR_H + 20, tmp);
      }

#if MESHWX_WEATHER
      // Row 4: the weather here, or an alert covering us (its "!" blinks)
      {
        bool alert = wxDashLine(tmp, sizeof(tmp));
        display.setColor(alert ? UIColor::title_txt : UIColor::primary_txt);
        display.drawTextCentered(cx, TOP_BAR_H + 30, tmp);
        if (alert) _needs_fast_refresh = true;
      }
#endif

      // Row 5: connection and GPS, short forms
      {
        char conn[20];
        bool pin = false;
#ifdef ENABLE_WIFI_INTERFACE
        IPAddress ip = WiFi.localIP();
        snprintf(conn, sizeof(conn), "%d.%d.%d.%d", ip[0], ip[1], ip[2], ip[3]);
#else
        if (_task->hasConnection()) snprintf(conn, sizeof(conn), "BT:ok");
        else if (!_task->isBluetoothEnabled()) snprintf(conn, sizeof(conn), "BT:off");
        else if (the_mesh.getBLEPin() != 0) { snprintf(conn, sizeof(conn), "Pin:%lu", (unsigned long)the_mesh.getBLEPin()); pin = true; }
        else snprintf(conn, sizeof(conn), "BT:wait");
#endif
#if ENV_INCLUDE_GPS == 1
        char gps[12];
        LocationProvider* nmea = sensors.getLocationProvider();
        if (!_task->getGPSState()) snprintf(gps, sizeof(gps), "GPS:off");
        else if (nmea == NULL || !nmea->isValid()) snprintf(gps, sizeof(gps), "GPS:--");
        else snprintf(gps, sizeof(gps), "GPS:%ldsat", nmea->satellitesCount());
        snprintf(tmp, sizeof(tmp), "%s  %s", conn, gps);
#else
        snprintf(tmp, sizeof(tmp), "%s", conn);
#endif
        display.setColor(pin ? UIColor::warning_txt : UIColor::secondary_txt);
        display.drawTextCentered(cx, TOP_BAR_H + 40, tmp);
      }

      return _needs_fast_refresh ? 1000 : 5000;
    }

    if (!_page_active) {
      // === LEVEL 1: CAROUSEL MODE (all pages except Home) ===
      const char* page_title = "";
      char summary_buf[32];
      const char* page_summary = "";

      switch ((HomePage)_page) {
        case MESSAGES: page_title = "Messages";
          snprintf(summary_buf, sizeof(summary_buf), "%d messages", _task->_msg_log_count);
          page_summary = summary_buf; break;
#if MESHWX_WEATHER
        case WEATHER: page_title = "Weather"; wxDashLine(summary_buf, sizeof(summary_buf), false); page_summary = summary_buf; break;
#endif
        case PRESETS: page_title = "Quick Msg"; page_summary = "Quick messages"; break;
        case RECENT: page_title = "Recent"; page_summary = "Recently heard"; break;
        case TRACE: page_title = "Contacts";
          snprintf(summary_buf, sizeof(summary_buf), "%d contacts", the_mesh.getNumContacts());
          page_summary = summary_buf; break;
        case NEARBY: page_title = "Nearby";
          if (_scan_count > 0) { snprintf(summary_buf, sizeof(summary_buf), "%d found", _scan_count); page_summary = summary_buf; }
          else page_summary = "Scan nearby";
          break;
        case SIGNALS: page_title = "Signals";
          if (_task->_signal_count > 0) {
            snprintf(summary_buf, sizeof(summary_buf), "%d repeaters", _task->_signal_count);
            page_summary = summary_buf;
          } else page_summary = "No signals";
          break;
        case RADIO: page_title = "Radio";
          snprintf(summary_buf, sizeof(summary_buf), "%.3f SF%d", _node_prefs->freq, _node_prefs->sf);
          page_summary = summary_buf; break;
        case PACKETS: page_title = "Packets";
          snprintf(summary_buf, sizeof(summary_buf), "%d packets", _task->_pkt_log_count);
          page_summary = summary_buf; break;
        case ADVERT: page_title = "Advert"; page_summary = "Send advert"; break;
#if ENV_INCLUDE_GPS == 1
        case GPS: page_title = "GPS"; {
          bool gps_on = _task->getGPSState();
          LocationProvider* nmea = sensors.getLocationProvider();
          page_summary = gps_on ? (nmea && nmea->isValid() ? "GPS: fix" : "GPS: no fix") : "GPS: off";
        } break;
        case NAV: page_title = "Navigation"; page_summary = "Nav & compass"; break;
#endif
#if UI_SENSORS_PAGE == 1
        case SENSORS: page_title = "Sensors"; page_summary = "Sensor data"; break;
#endif
        case SETTINGS: page_title = "Settings"; page_summary = "Device settings"; break;
        case SHUTDOWN: page_title = "Hibernate"; page_summary = "Power off"; break;
        default: page_title = "?"; page_summary = ""; break;
      }

      // Page title (centered, with arrows)
      display.setColor(UIColor::title_txt);
      display.setTextSize(2);
      display.drawTextCentered(display.width() / 2, 24, page_title);

      // Arrow indicators
      display.setTextSize(1);
      display.setColor(UIColor::primary_txt);
      display.setCursor(4, 28);
      display.print("<");
      display.setCursor(display.width() - 10, 28);
      display.print(">");

      // Summary line
      display.setColor(UIColor::secondary_txt);
      display.drawTextCentered(display.width() / 2, 46, page_summary);

      // Page number
      snprintf(tmp, sizeof(tmp), "%d/%d", _page + 1, (int)HomePage::Count);
      display.setColor(UIColor::secondary_txt);
      display.drawTextCentered(display.width() / 2, 56, tmp);

      return 5000;
    }

    // === LEVEL 2: INSIDE PAGE (full screen) ===

    if (_page == HomePage::MESSAGES) {
      display.setTextSize(1);

      if (_msg_detail && _task->_msg_log_count > 0) {
        // Scrollable detail view for selected message
        int log_idx = getFilteredMsgIndex(_msg_sel);
        if (log_idx < 0) { _msg_detail = false; _msg_reply_menu = false; log_idx = 0; }
        int buf_idx = (_task->_msg_log_next - 1 - log_idx + MSG_LOG_SIZE) % MSG_LOG_SIZE;
        auto& entry = _task->_msg_log[buf_idx];

        // Build detail items: Message text lines, separator, then metadata
        char detail_items[28][48];
        uint8_t detail_count = 0;

        // Full message text, word-wrapped
        {
          int chars_per_line = display.width() / 6;  // ~21 for 128px display
          if (chars_per_line > 46) chars_per_line = 46;
          if (chars_per_line < 10) chars_per_line = 10;
          // Filter the text for display (replace multi-byte UTF-8 with blocks)
          char filtered_text[168];
          display.translateUTF8ToBlocks(filtered_text, entry.text, sizeof(filtered_text));
          const char* src = filtered_text;
          int src_len = strlen(src);
          int pos = 0;
          while (pos < src_len && detail_count < 16) {  // max 16 lines for message
            // Find how much fits on this line
            int line_end = pos + chars_per_line;
            if (line_end >= src_len) {
              line_end = src_len;
            } else {
              // Try to break at a space
              int brk = line_end;
              while (brk > pos && src[brk] != ' ') brk--;
              if (brk > pos) line_end = brk;
            }
            int len = line_end - pos;
            memcpy(detail_items[detail_count], &src[pos], len);
            detail_items[detail_count][len] = '\0';
            detail_count++;
            pos = line_end;
            // Skip the space at the break point
            if (pos < src_len && src[pos] == ' ') pos++;
          }
        }

        // Separator
        uint8_t separator_idx = detail_count;
        strcpy(detail_items[detail_count], "---");
        detail_count++;

        // Timestamp
        if (entry.timestamp > 1577836800) { // after 2020-01-01
          uint32_t t = entry.timestamp + tzSecs();
          int mins = (t / 60) % 60;
          int hours = (t / 3600) % 24;
          int days = (int)(t / 86400);
          int year = 1970;
          while (true) {
            int ydays = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ? 366 : 365;
            if (days < ydays) break;
            days -= ydays;
            year++;
          }
          static const int mdays[] = {31,28,31,30,31,30,31,31,30,31,30,31};
          static const char* mnames[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
          bool leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
          int month = 0;
          for (month = 0; month < 12; month++) {
            int md = mdays[month] + ((month == 1 && leap) ? 1 : 0);
            if (days < md) break;
            days -= md;
          }
          snprintf(detail_items[detail_count], sizeof(detail_items[0]),
                   "%02d-%s %02d:%02d", days + 1, mnames[month], hours, mins);
        } else {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Time: unknown");
        }
        detail_count++;

        // Item 1: From
        if (entry.is_sent) {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "From: You");
        } else if (entry.channel_idx >= 0) {
          // Channel messages: sender is anonymous, show as "someone"
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "From: someone");
        } else {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "From: %s", entry.origin);
        }
        detail_count++;

        // Item 1: To (channel or DM target)
        if (entry.channel_idx >= 0) {
          ChannelDetails cd;
          if (the_mesh.getChannel(entry.channel_idx, cd)) {
            snprintf(detail_items[detail_count], sizeof(detail_items[0]), "To: %s%s",
                     cd.name[0] == '#' ? "" : "#", cd.name);
          } else {
            snprintf(detail_items[detail_count], sizeof(detail_items[0]), "To: Ch %d", entry.channel_idx);
          }
        } else if (entry.is_sent) {
          if (entry.contact_name[0] != '\0') {
            snprintf(detail_items[detail_count], sizeof(detail_items[0]), "To: %s", entry.contact_name);
          } else {
            snprintf(detail_items[detail_count], sizeof(detail_items[0]), "To: broadcast");
          }
        } else {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "To: You");
        }
        detail_count++;

        // Item 2: Hops
        if (entry.is_sent) {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Hops: local");
        } else if (entry.path_len == 0xFF) {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Hops: DM (direct)");
        } else {
          uint8_t hops = entry.path_len & 0x3F;  // low 6 bits = hop count (top 2 = hash size)
          if (hops == 0) {
            snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Hops: 0 (direct)");
          } else {
            snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Hops: %d", hops);
          }
        }
        detail_count++;

        // Signal + Path lines (tracked for repeater nav)
        int signal_detail_idx = -1;
        int path_detail_idx = -1;
        int path_count_for_nav = 0;
        int heard_detail_idx = -1;
        int heard_count_for_nav = 0;
        int heard_rpt_map[MAX_PATH_SIZE]; // maps display index -> repeat_path[] index

        // Sent messages: Repeats, repeat Signal, repeat Path (Heard by)
        if (entry.is_sent && entry.heard_repeats > 0) {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]),
                   "Repeats: %d", entry.heard_repeats);
          detail_count++;

          if (entry.repeat_rssi != 0) {
            signal_detail_idx = detail_count;
            float rsnr = (float)entry.repeat_snr_x4 / 4.0f;
            snprintf(detail_items[detail_count], sizeof(detail_items[0]),
                     "Signal: %d/%.1f", entry.repeat_rssi, rsnr);
            detail_count++;
          }

          if (entry.repeat_path_len > 0) {
            // Build heard-by list, only including repeaters with signal data
            // Each entry shows first byte for compactness; full hash visible on selection.
            uint8_t rphs = entry.repeat_path_hash_size > 0 ? entry.repeat_path_hash_size : 1;
            int heard_shown = 0;
            char* p = detail_items[detail_count];
            int pos = snprintf(p, sizeof(detail_items[0]), "Heard by:");
            for (int i = 0; i < entry.repeat_path_len && pos < (int)sizeof(detail_items[0]) - 4; i++) {
              if (entry.repeat_path_rssi[i] == 0) continue; // skip no-signal (intermediate hops)
              if (heard_shown > 0) {
                pos += snprintf(p + pos, sizeof(detail_items[0]) - pos, ",");
              }
              heard_rpt_map[heard_shown] = i; // map display index -> repeat_path index
              pos += snprintf(p + pos, sizeof(detail_items[0]) - pos, "%02X", entry.repeat_path[i * rphs]);
              heard_shown++;
            }
            if (heard_shown > 0) {
              heard_detail_idx = detail_count;
              heard_count_for_nav = heard_shown;
              detail_count++;
            }
          }
        }

        // Sent DM: Delivery status
        if (entry.is_sent && entry.channel_idx < 0 && entry.contact_name[0] != '\0') {
          if (entry.delivered) {
            snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Delivered");
          } else if (entry.expected_ack != 0) {
            snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Pending...");
          }
          if (entry.delivered || entry.expected_ack != 0) detail_count++;
        }

        // Signal (RSSI/SNR) for received messages and delivered sent DMs
        if (entry.rssi != 0 && (!entry.is_sent || entry.delivered)) {
          signal_detail_idx = detail_count;
          float snr = (float)entry.snr_x4 / 4.0f;
          snprintf(detail_items[detail_count], sizeof(detail_items[0]),
                   "%s %d/%.1f", entry.is_sent ? "ACK Signal:" : "Signal:", entry.rssi, snr);
          detail_count++;
        }

        // Received messages: Path (only if there are repeater hops)
        // Path line shows first byte per hop for compactness; full hash shown in Hop: line on selection.
        if (!entry.is_sent && entry.path_len > 0 && entry.path_len != 0xFF) {
          uint8_t phs = entry.path_hash_size > 0 ? entry.path_hash_size : 1;
          path_detail_idx = detail_count;
          path_count_for_nav = entry.path_len;
          char* p = detail_items[detail_count];
          int pos = snprintf(p, 6, "Path:");
          for (int i = 0; i < entry.path_len && pos < 46; i++) {
            if (i > 0) {
              pos += snprintf(p + pos, sizeof(detail_items[0]) - pos, ">");
            }
            pos += snprintf(p + pos, sizeof(detail_items[0]) - pos, "%02X", entry.path[i * phs]);
          }
          detail_count++;

          // When a hop is selected, show its identity on a dedicated line: the resolved
          // repeater NAME if we can pin it down uniquely, else the full hash hex (with an
          // "(ambig)" marker when a short prefix matches more than one contact).
          if (_path_sel >= 0 && _path_sel < entry.path_len) {
            char* hp = detail_items[detail_count];
            const uint8_t* hop_hash = &entry.path[_path_sel * phs];
            ContactInfo hci;
            int hm = resolveRepeaterContact(hop_hash, phs, hci);
            if (hm == 1) {
              snprintf(hp, sizeof(detail_items[0]), "Hop %d: %s", _path_sel + 1, hci.name);
            } else {
              int hpos = snprintf(hp, sizeof(detail_items[0]), "Hop %d: ", _path_sel + 1);
              for (uint8_t b = 0; b < phs; b++) {
                hpos += snprintf(hp + hpos, sizeof(detail_items[0]) - hpos, "%02X",
                                 entry.path[_path_sel * phs + b]);
              }
              if (hm == 2) snprintf(hp + hpos, sizeof(detail_items[0]) - hpos, " (ambig)");
            }
            detail_count++;
          }
        }

        // Reply options
        uint8_t reply_start_idx = detail_count;
        if (entry.channel_idx >= 0 && !entry.is_sent && _msg_reply_menu) {
          // Showing reply type selection for channel message
          snprintf(detail_items[detail_count], sizeof(detail_items[0]),
                   "%sReply @Ch", _msg_reply_sel == 0 ? "> " : "  ");
          detail_count++;
          snprintf(detail_items[detail_count], sizeof(detail_items[0]),
                   "%sReply DM", _msg_reply_sel == 1 ? "> " : "  ");
          detail_count++;
        } else if (entry.channel_idx >= 0 && !entry.is_sent) {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Enter=Reply");
          detail_count++;
        } else if (entry.contact_name[0] != '\0' && !entry.is_sent) {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Enter=Reply DM");
          detail_count++;
        } else if (entry.is_sent && entry.heard_repeats == 0 && !entry.delivered) {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Enter=Resend");
          detail_count++;
        } else {
          snprintf(detail_items[detail_count], sizeof(detail_items[0]), "Cancel=Back");
          detail_count++;
        }

        // Clamp scroll (ensure last items visible at most)
        int detail_visible = 4;
        int max_scroll = detail_count > detail_visible ? detail_count - detail_visible : 0;
        if (_msg_detail_scroll > max_scroll) _msg_detail_scroll = max_scroll;

        // Header
        display.setColor(UIColor::title_txt);
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, "-- Msg Detail --");

        // Clamp path selection to valid range
        int nav_path_len = path_count_for_nav > 0 ? path_count_for_nav : heard_count_for_nav;
        if (_path_sel >= nav_path_len && nav_path_len > 0) _path_sel = nav_path_len - 1;
        if (nav_path_len == 0) _path_sel = -1;

        // Update Signal line for sent messages when a repeater is selected
        if (entry.is_sent && _path_sel >= 0 && signal_detail_idx >= 0 && heard_detail_idx >= 0) {
          // Map display index to actual repeat_path index
          int rp_idx = (_path_sel < heard_count_for_nav) ? heard_rpt_map[_path_sel] : _path_sel;
          uint8_t rphs = entry.repeat_path_hash_size > 0 ? entry.repeat_path_hash_size : 1;
          // Build full hash hex string (up to 3 bytes = 6 hex chars)
          char hash_hex[8];
          int hp = 0;
          for (uint8_t b = 0; b < rphs && hp + 2 < (int)sizeof(hash_hex); b++) {
            hp += snprintf(hash_hex + hp, sizeof(hash_hex) - hp, "%02X",
                           entry.repeat_path[rp_idx * rphs + b]);
          }
          hash_hex[hp] = '\0';
          int16_t sel_rssi = entry.repeat_path_rssi[rp_idx];
          float sel_snr = (float)entry.repeat_path_snr_x4[rp_idx] / 4.0f;
          if (sel_rssi != 0) {
            snprintf(detail_items[signal_detail_idx], sizeof(detail_items[0]),
                     "[%s] %d/%.1f", hash_hex, sel_rssi, sel_snr);
          } else {
            snprintf(detail_items[signal_detail_idx], sizeof(detail_items[0]),
                     "[%s] no signal", hash_hex);
          }
        }

        // Render visible items from scroll offset (11px spacing to fit 4 rows in 64px display)
        int y = TOP_BAR_H + 10;
        for (int i = _msg_detail_scroll; i < _msg_detail_scroll + detail_visible && i < detail_count; i++, y += 10) {
          bool is_path_line = ((i == path_detail_idx) || (i == heard_detail_idx));
          if (is_path_line) {
            // Render path/heard-by with per-repeater highlighting
            const char* text = detail_items[i];
            // Find the colon to print prefix
            const char* colon = strchr(text, ':');
            int prefix_len = colon ? (int)(colon - text + 1) : 0;
            display.setColor(UIColor::secondary_txt);
            display.setCursor(0, y);
            char prefix[12];
            if (prefix_len > 0 && prefix_len < (int)sizeof(prefix)) {
              memcpy(prefix, text, prefix_len);
              prefix[prefix_len] = '\0';
              display.print(prefix);
            }
            // Render each repeater hash with horizontal scroll to keep selected visible
            const char* p = text + prefix_len;
            int prefix_w = prefix_len > 0 ? display.getTextWidth(prefix) : 0;
            int max_x = display.width();
            int avail_w = max_x - prefix_w;

            // Pre-compute x positions of each repeater to determine scroll offset
            int rpt_positions[MAX_PATH_SIZE];
            int rpt_widths[MAX_PATH_SIZE];
            int sep_widths[MAX_PATH_SIZE]; // separator before each repeater (comma)
            int n_rpts = 0;
            int total_w = 0;
            {
              const char* q = p;
              while (*q && n_rpts < MAX_PATH_SIZE) {
                sep_widths[n_rpts] = 0;
                if ((*q >= '0' && *q <= '9') || (*q >= 'A' && *q <= 'F') || (*q >= 'a' && *q <= 'f')) {
                  char hex[3] = { q[0], q[1] ? q[1] : '\0', '\0' };
                  rpt_positions[n_rpts] = total_w;
                  rpt_widths[n_rpts] = display.getTextWidth(hex);
                  total_w += rpt_widths[n_rpts];
                  q += (q[1] && q[1] != '>' && q[1] != ',') ? 2 : 1;
                  n_rpts++;
                } else {
                  char sep[2] = { *q, '\0' };
                  int sw = display.getTextWidth(sep);
                  total_w += sw;
                  // Attribute separator width to next repeater
                  if (n_rpts < MAX_PATH_SIZE) sep_widths[n_rpts] = sw;
                  // Shift positions of subsequent repeaters
                  q++;
                }
              }
            }

            // Compute scroll offset to keep selected repeater visible
            int scroll_x = 0;
            if (_path_sel >= 0 && _path_sel < n_rpts && total_w > avail_w) {
              int sel_left = rpt_positions[_path_sel];
              int sel_right = sel_left + rpt_widths[_path_sel];
              if (sel_right - scroll_x > avail_w) {
                scroll_x = sel_right - avail_w;
              }
              if (sel_left < scroll_x) {
                scroll_x = sel_left;
              }
            }

            // Render with scroll offset
            int rpt_idx = 0;
            int cur_x = prefix_w;
            int content_x = 0; // position in content space (before scroll)
            while (*p) {
              if ((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'F') || (*p >= 'a' && *p <= 'f')) {
                char hex[3] = { p[0], p[1] ? p[1] : '\0', '\0' };
                int hw = display.getTextWidth(hex);
                int draw_x = prefix_w + content_x - scroll_x;
                if (draw_x >= prefix_w && draw_x + hw <= max_x) {
                  if (rpt_idx == _path_sel) {
                    display.setColor(UIColor::title_txt);
                    display.fillRect(draw_x, y, hw + 1, 10);
                    display.setColor(UIColor::window_bkg);
                    display.setCursor(draw_x, y);
                    display.print(hex);
                  } else {
                    display.setColor(UIColor::secondary_txt);
                    display.setCursor(draw_x, y);
                    display.print(hex);
                  }
                }
                content_x += hw;
                p += (p[1] && p[1] != '>' && p[1] != ',') ? 2 : 1;
                rpt_idx++;
              } else {
                char sep[2] = { *p, '\0' };
                int sw = display.getTextWidth(sep);
                int draw_x = prefix_w + content_x - scroll_x;
                if (draw_x >= prefix_w && draw_x + sw <= max_x) {
                  display.setColor(UIColor::secondary_txt);
                  display.setCursor(draw_x, y);
                  display.print(sep);
                }
                content_x += sw;
                p++;
              }
            }
          } else {
            if (i < separator_idx) {
              display.setColor(entry.is_sent ? UIColor::title_txt : UIColor::primary_txt);
            } else if (i >= reply_start_idx) {
              display.setColor(UIColor::primary_txt);
            } else {
              display.setColor(UIColor::secondary_txt);
            }
            display.drawTextEllipsized(0, y, display.width(), detail_items[i]);
          }
        }
      } else {
        // Rebuild filter list and compute filtered counts
        rebuildMsgFilters();
        int filtered_total = countFilteredMsgs();
        if (_msg_sel >= filtered_total && filtered_total > 0) _msg_sel = filtered_total - 1;

        // Clear UI unread counter when viewing messages
        if (filtered_total > 0) _task->clearUnread();

        display.setColor(UIColor::title_txt);
        char hdr[40];
        // Show filter name in header
        if (_msg_filter == 0) {
          snprintf(hdr, sizeof(hdr), "- All (%d/%d) -",
                   filtered_total > 0 ? _msg_sel + 1 : 0, filtered_total);
        } else {
          int fval = _msg_filter_channels[_msg_filter];
          if (fval >= 0) {
            // Channel filter
            ChannelDetails cd;
            const char* ch_name = "Ch?";
            if (the_mesh.getChannel(fval, cd)) {
              ch_name = cd.name;
            }
            snprintf(hdr, sizeof(hdr), "- %s%s (%d/%d) -",
                     ch_name[0] == '#' ? "" : "#", ch_name,
                     filtered_total > 0 ? _msg_sel + 1 : 0, filtered_total);
          } else {
            // DM filter
            int dm_idx = -fval - 2;
            const char* dm_name = (dm_idx >= 0 && dm_idx < 4) ? _msg_filter_dm_names[dm_idx] : "?";
            snprintf(hdr, sizeof(hdr), "- DM:%s (%d/%d) -",
                     dm_name, filtered_total > 0 ? _msg_sel + 1 : 0, filtered_total);
          }
        }
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, hdr);

        if (_msg_compose_menu) {
          // === Quick-send compose menu overlay ===
          // Build list of non-empty presets
          int preset_count = 0;
          int preset_indices[PRESET_MSG_COUNT];
          for (int i = 0; i < PRESET_MSG_COUNT; i++) {
            if (i == PRESET_GPS_INDEX) continue;  // skip GPS slot
            if (preset_messages[i] && preset_messages[i][0] != '\0') {
              preset_indices[preset_count++] = i;
            }
          }
          int total_items = 1 + preset_count;  // Keyboard + presets
          int visible = 4;
          int scroll_top = 0;
          if (_msg_compose_sel >= visible) scroll_top = _msg_compose_sel - visible + 1;
          if (scroll_top > total_items - visible) scroll_top = total_items - visible;
          if (scroll_top < 0) scroll_top = 0;
          int y = TOP_BAR_H + 10;
          for (int v = scroll_top; v < scroll_top + visible && v < total_items; v++, y += 10) {
            bool is_sel = (v == (int)_msg_compose_sel);
            display.setColor(is_sel ? UIColor::title_txt : UIColor::secondary_txt);
            if (is_sel) {
              display.setCursor(0, y);
              display.print(">");
            }
            const char* label;
            if (v == 0) {
              label = "[Keyboard]";
            } else {
              label = preset_messages[preset_indices[v - 1]];
            }
            display.drawTextEllipsized(8, y, display.width() - 8, label);
          }
        } else if (filtered_total == 0 && !_msg_target_menu) {
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(display.width() / 2, TOP_BAR_H + 24, "No messages yet");
          // Hint: compose is below
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(display.width() / 2, 57, "...");
        } else if (_msg_filter > 0) {
          // === Multi-line rendering for filtered views ===
          bool is_channel_filter = (_msg_filter_channels[_msg_filter] >= 0);
          // Reset vscroll when selection changes
          if (_msg_sel != _msg_sel_prev) {
            _msg_sel_prev = _msg_sel;
            // Ensure selected message is visible by adjusting _msg_vscroll below
          }
          int char_w = display.getTextWidth("A");
          int avail_w = display.width() - 12; // text area width (after indent)
          int chars_per_line = (char_w > 0) ? avail_w / char_w : 20;
          int indent_px = 12;  // continuation line indent

          // Build display lines: walk messages from top, computing line counts
          // First compute which display line the selected message starts at
          int display_lines = 4;  // visible lines on screen
          int sel_start_line = 0;
          for (int v = 0; v < (int)_msg_sel && v < filtered_total; v++) {
            int log_idx = getFilteredMsgIndex(v);
            if (log_idx < 0) break;
            int buf_idx = (_task->_msg_log_next - 1 - log_idx + MSG_LOG_SIZE) % MSG_LOG_SIZE;
            auto& entry = _task->_msg_log[buf_idx];
            char prefix[8] = "";
            if (entry.is_sent && entry.channel_idx < 0 && entry.delivered) {
              snprintf(prefix, sizeof(prefix), "(D) ");
            } else if (entry.is_sent && entry.heard_repeats > 0) {
              snprintf(prefix, sizeof(prefix), "(%d) ", entry.heard_repeats);
            } else if (!entry.is_sent && entry.path_len > 0 && entry.path_len != 0xFF) {
              snprintf(prefix, sizeof(prefix), "<%02X> ", entry.path[(entry.path_len - 1) * (entry.path_hash_size > 0 ? entry.path_hash_size : 1)]);
            }
            char line[104];
            if (is_channel_filter)
              snprintf(line, sizeof(line), "%s%s", prefix, entry.text);
            else
              snprintf(line, sizeof(line), "%s%s: %s", prefix, entry.origin, entry.text);
            int line_len = strlen(line);
            // First line has full width, continuation lines have reduced width
            int first_chars = (avail_w - 0) / char_w;  // no indent on first line
            int cont_chars = (avail_w - indent_px) / char_w;
            if (first_chars < 1) first_chars = 1;
            if (cont_chars < 1) cont_chars = 1;
            int msg_lines = 1;
            if (line_len > first_chars) {
              int remaining = line_len - first_chars;
              msg_lines += (remaining + cont_chars - 1) / cont_chars;
            }
            sel_start_line += msg_lines;
          }
          // Adjust vscroll to keep selected message visible
          // First try to show the end of the message
          {
            int log_idx = getFilteredMsgIndex(_msg_sel);
            if (log_idx >= 0) {
              int buf_idx = (_task->_msg_log_next - 1 - log_idx + MSG_LOG_SIZE) % MSG_LOG_SIZE;
              auto& entry = _task->_msg_log[buf_idx];
              char prefix[8] = "";
              if (entry.is_sent && entry.channel_idx < 0 && entry.delivered) {
                snprintf(prefix, sizeof(prefix), "(D) ");
              } else if (entry.is_sent && entry.heard_repeats > 0) {
                snprintf(prefix, sizeof(prefix), "(%d) ", entry.heard_repeats);
              } else if (!entry.is_sent && entry.path_len > 0 && entry.path_len != 0xFF) {
                snprintf(prefix, sizeof(prefix), "<%02X> ", entry.path[(entry.path_len - 1) * (entry.path_hash_size > 0 ? entry.path_hash_size : 1)]);
              }
              char line[104];
              if (is_channel_filter)
                snprintf(line, sizeof(line), "%s%s", prefix, entry.text);
              else
                snprintf(line, sizeof(line), "%s%s: %s", prefix, entry.origin, entry.text);
              int line_len = strlen(line);
              int first_chars = avail_w / char_w;
              int cont_chars = (avail_w - indent_px) / char_w;
              if (first_chars < 1) first_chars = 1;
              if (cont_chars < 1) cont_chars = 1;
              int msg_lines = 1;
              if (line_len > first_chars) {
                int remaining = line_len - first_chars;
                msg_lines += (remaining + cont_chars - 1) / cont_chars;
              }
              int sel_end_line = sel_start_line + msg_lines;
              if (sel_end_line > _msg_vscroll + display_lines)
                _msg_vscroll = sel_end_line - display_lines;
            }
          }
          // Then ensure the START is always visible (takes precedence over end)
          if (sel_start_line < _msg_vscroll) _msg_vscroll = sel_start_line;
          if (_msg_vscroll < 0) _msg_vscroll = 0;

          // Now render: walk messages, skip display lines before _msg_vscroll
          int cur_dline = 0;
          int y = TOP_BAR_H + 10;
          int lines_drawn = 0;
          for (int v = 0; v < filtered_total && lines_drawn < display_lines; v++) {
            int log_idx = getFilteredMsgIndex(v);
            if (log_idx < 0) break;
            int buf_idx = (_task->_msg_log_next - 1 - log_idx + MSG_LOG_SIZE) % MSG_LOG_SIZE;
            auto& entry = _task->_msg_log[buf_idx];
            char prefix[8] = "";
            if (entry.is_sent && entry.channel_idx < 0 && entry.delivered) {
              snprintf(prefix, sizeof(prefix), "(D) ");
            } else if (entry.is_sent && entry.heard_repeats > 0) {
              snprintf(prefix, sizeof(prefix), "(%d) ", entry.heard_repeats);
            } else if (!entry.is_sent && entry.path_len > 0 && entry.path_len != 0xFF) {
              snprintf(prefix, sizeof(prefix), "<%02X> ", entry.path[(entry.path_len - 1) * (entry.path_hash_size > 0 ? entry.path_hash_size : 1)]);
            }
            char line[104];
            if (is_channel_filter)
              snprintf(line, sizeof(line), "%s%s", prefix, entry.text);
            else
              snprintf(line, sizeof(line), "%s%s: %s", prefix, entry.origin, entry.text);
            int line_len = strlen(line);
            int first_chars = avail_w / char_w;
            int cont_chars = (avail_w - indent_px) / char_w;
            if (first_chars < 1) first_chars = 1;
            if (cont_chars < 1) cont_chars = 1;
            int msg_lines = 1;
            if (line_len > first_chars) {
              int remaining = line_len - first_chars;
              msg_lines += (remaining + cont_chars - 1) / cont_chars;
            }
            bool is_sel = (v == (int)_msg_sel);
            display.setColor(is_sel ? UIColor::title_txt :
                             (entry.is_sent ? UIColor::title_txt : UIColor::primary_txt));
            // Render each sub-line of this message
            int char_pos = 0;
            for (int sl = 0; sl < msg_lines && lines_drawn < display_lines; sl++) {
              if (cur_dline >= _msg_vscroll) {
                int x_off = (sl == 0) ? 0 : indent_px;
                int max_ch = (sl == 0) ? first_chars : cont_chars;
                // Draw selection marker on first visible line of selected msg
                if (is_sel && sl == 0) {
                  display.setCursor(0, y);
                  display.print(">");
                }
                // Extract substring
                char sub[104];
                int copy_len = line_len - char_pos;
                if (copy_len > max_ch) copy_len = max_ch;
                memcpy(sub, &line[char_pos], copy_len);
                sub[copy_len] = '\0';
                display.setCursor(x_off + (is_sel && sl == 0 ? 8 : (sl == 0 ? 8 : 0)), y);
                display.drawTextEllipsized(x_off + (sl == 0 ? 8 : 0), y,
                                           (sl == 0 ? avail_w : avail_w - indent_px + 12), sub);
                y += 10;
                lines_drawn++;
              }
              int max_ch = (sl == 0) ? first_chars : cont_chars;
              char_pos += max_ch;
              cur_dline++;
            }
            // Skip remaining lines if message extends past visible area
            if (cur_dline < _msg_vscroll) {
              // This message was entirely above the visible area, skip it
            }
          }
          // Hint: compose is below when on last message
          if (_msg_sel >= filtered_total - 1) {
            display.setColor(UIColor::secondary_txt);
            display.drawTextCentered(display.width() / 2, 57, "...");
          }
        } else if (_msg_target_menu) {
          // === Channel/DM target chooser overlay (All tab) ===
          int y = TOP_BAR_H + 16;
          const char* opts[2] = { "[Channel...]", "[DM...]" };
          for (int i = 0; i < 2; i++, y += 14) {
            display.setColor(i == _msg_target_sel ? UIColor::title_txt : UIColor::secondary_txt);
            if (i == _msg_target_sel) {
              display.setCursor(0, y);
              display.print(">");
            }
            display.setCursor(8, y);
            display.print(opts[i]);
          }
        } else {
          // === Original single-line rendering for "All" view ===
          // Reset scroll when selection changes
          if (_msg_sel != _msg_sel_prev) {
            _msg_scroll_px = 0;
            _msg_sel_prev = _msg_sel;
          }

          int visible = 4;
          int total = filtered_total;
          int scroll_top = 0;
          if (_msg_sel >= visible) scroll_top = _msg_sel - visible + 1;
          if (scroll_top > total - visible) scroll_top = total - visible;
          if (scroll_top < 0) scroll_top = 0;

          int avail_w = display.width() - 8; // pixels available for text after ">" marker
          int y = TOP_BAR_H + 10;
          for (int v = scroll_top; v < scroll_top + visible && v < total; v++, y += 10) {
            int log_idx = getFilteredMsgIndex(v);
            if (log_idx < 0) break;
            int buf_idx = (_task->_msg_log_next - 1 - log_idx + MSG_LOG_SIZE) % MSG_LOG_SIZE;
            auto& entry = _task->_msg_log[buf_idx];
            display.setColor(entry.is_sent ? UIColor::title_txt : UIColor::primary_txt);
            if (v == _msg_sel) {
              display.setCursor(0, y);
              display.print(">");
            }
            // Build prefix (fixed) and body (scrollable) separately
            char prefix[8] = "";
            char line[80];
            if (entry.is_sent && entry.channel_idx < 0 && entry.delivered) {
              snprintf(prefix, sizeof(prefix), "(D) ");
            } else if (entry.is_sent && entry.heard_repeats > 0) {
              snprintf(prefix, sizeof(prefix), "(%d) ", entry.heard_repeats);
            } else if (!entry.is_sent && entry.path_len > 0 && entry.path_len != 0xFF) {
              snprintf(prefix, sizeof(prefix), "<%02X> ", entry.path[(entry.path_len - 1) * (entry.path_hash_size > 0 ? entry.path_hash_size : 1)]);
            }
            snprintf(line, sizeof(line), "%s: %s", entry.origin, entry.text);

            int prefix_w = display.getTextWidth(prefix);
            int body_x = 8 + prefix_w;
            int body_avail = avail_w - prefix_w;

            if (v == _msg_sel) {
              // Draw fixed prefix
              if (prefix[0]) {
                display.setCursor(8, y);
                display.print(prefix);
              }
              // Selected item: horizontal scroll if text exceeds width
              int text_w = display.getTextWidth(line);
              if (text_w > body_avail) {
                int char_w = display.getTextWidth("A");
                int char_off = (char_w > 0) ? _msg_scroll_px / char_w : 0;
                int line_len = strlen(line);
                if (char_off >= line_len) {
                  _msg_scroll_px = 0;
                  char_off = 0;
                }
                display.drawTextEllipsized(body_x, y, body_avail, &line[char_off]);
                _msg_scroll_px += char_w;
              } else {
                display.drawTextEllipsized(body_x, y, body_avail, line);
              }
            } else {
              // Non-selected: draw prefix + body together, ellipsized
              char full[88];
              snprintf(full, sizeof(full), "%s%s", prefix, line);
              display.drawTextEllipsized(8, y, avail_w, full);
            }
          }
          // Hint: compose is below when on last message
          if (_msg_sel >= filtered_total - 1) {
            display.setColor(UIColor::secondary_txt);
            display.drawTextCentered(display.width() / 2, 57, "...");
          }
        }
      }
#if MESHWX_WEATHER
    } else if (_page == HomePage::WEATHER) {
      renderWeather(display);
#endif
    } else if (_page == HomePage::PRESETS) {
      display.setColor(UIColor::title_txt);
      display.setTextSize(1);

      if (_preset_target_choosing) {
        // Sub-menu: choose Channel or DM target
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, "-- Send To --");

        int y = TOP_BAR_H + 16;
        const char* opts[2] = { "[Channel...]", "[DM...]" };
        for (int i = 0; i < 2; i++, y += 14) {
          if (i == _preset_target_sel) {
            display.setColor(UIColor::title_txt);
            display.setCursor(0, y);
            display.print(">");
          }
          display.setColor(i == _preset_target_sel ? UIColor::title_txt : UIColor::secondary_txt);
          display.setCursor(8, y);
          display.print(opts[i]);
        }
      } else if (_preset_edit_mode) {
        // Edit/Delete sub-menu: list all presets with delete option
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, "-- Edit Presets --");

        // Count non-empty presets
        int preset_count = 0;
        for (int i = 0; i < PRESET_MSG_COUNT; i++) {
          if (preset_buf[i][0] != '\0') preset_count++;
        }
        if (_preset_edit_sel >= preset_count) _preset_edit_sel = preset_count > 0 ? preset_count - 1 : 0;

        if (preset_count == 0) {
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(display.width() / 2, TOP_BAR_H + 24, "No presets");
        } else {
          int visible = 4;
          int scroll_top = 0;
          if (_preset_edit_sel >= visible) scroll_top = _preset_edit_sel - visible + 1;
          if (scroll_top > preset_count - visible) scroll_top = preset_count - visible;
          if (scroll_top < 0) scroll_top = 0;

          int y = TOP_BAR_H + 10;
          int vi = 0;
          for (int i = 0; i < PRESET_MSG_COUNT && vi < scroll_top + visible; i++) {
            if (preset_buf[i][0] == '\0') continue;
            if (vi < scroll_top) { vi++; continue; }
            if (vi == _preset_edit_sel) {
              display.setColor(UIColor::title_txt);
              display.setCursor(0, y);
              display.print(">");
            }
            display.setColor(vi == _preset_edit_sel ? UIColor::title_txt : UIColor::secondary_txt);
            display.drawTextEllipsized(8, y, display.width() - 8, preset_buf[i]);
            y += 10;
            vi++;
          }
        }
      } else {
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, "-- Quick Msg --");

        // items: presets + [Compose] + [Reply DM] + [Send GPS DM] + [Channel Msg] + [Add Msg] + [Edit/Delete]
        int total_items = PRESET_MSG_COUNT + 6;
        int visible = 4;
        int scroll_top = 0;
        if (_preset_sel >= visible) scroll_top = _preset_sel - visible + 1;
        if (scroll_top > total_items - visible) scroll_top = total_items - visible;
        if (scroll_top < 0) scroll_top = 0;

        int y = TOP_BAR_H + 10;
        for (int i = scroll_top; i < scroll_top + visible && i < total_items; i++, y += 10) {
          if (i == _preset_sel && !_sb_active) {
            display.setColor(UIColor::title_txt);
            display.setCursor(0, y);
            display.print(">");
          }
          display.setColor(i == _preset_sel ? UIColor::title_txt : UIColor::secondary_txt);
          const char* label;
          if (i < PRESET_MSG_COUNT) {
            label = (i == PRESET_GPS_INDEX) ? "Send Location" : preset_messages[i];
          } else if (i == PRESET_MSG_COUNT) {
            label = "[Compose...]";
          } else if (i == PRESET_MSG_COUNT + 1) {
            label = "[Reply DM...]";
          } else if (i == PRESET_MSG_COUNT + 2) {
            label = "[Send GPS DM...]";
          } else if (i == PRESET_MSG_COUNT + 3) {
            label = "[Channel Msg...]";
          } else if (i == PRESET_MSG_COUNT + 4) {
            label = "[+ Add Message]";
          } else {
            label = "[Edit/Delete]";
          }
          display.drawTextEllipsized(8, y, display.width() - 8, label);
        }
      }
    } else if (_page == HomePage::RECENT) {
      the_mesh.getRecentlyHeard(recent, UI_RECENT_LIST_SIZE);
      display.setColor(UIColor::primary_txt);
      int y = TOP_BAR_H + 2;
      for (int i = 0; i < UI_RECENT_LIST_SIZE; i++, y += 10) {
        auto a = &recent[i];
        if (a->name[0] == 0) continue;  // empty slot
        int secs = _rtc->getCurrentTime() - a->recv_timestamp;
        if (secs < 60) {
          sprintf(tmp, "%ds", secs);
          _needs_fast_refresh = true;
        } else if (secs < 60*60) {
          sprintf(tmp, "%dm", secs / 60);
        } else {
          sprintf(tmp, "%dh", secs / (60*60));
        }

        int timestamp_width = display.getTextWidth(tmp);
        int max_name_width = display.width() - timestamp_width - 1;

        char filtered_recent_name[sizeof(a->name)];
        display.translateUTF8ToBlocks(filtered_recent_name, a->name, sizeof(filtered_recent_name));
        display.drawTextEllipsized(0, y, max_name_width, filtered_recent_name);
        display.setCursor(display.width() - timestamp_width - 1, y);
        display.print(tmp);
      }
    } else if (_page == HomePage::TRACE) {
      display.setTextSize(1);
      if (_ct_gps_pending || _ct_gps_done || _ct_gps_no_fix) {
        display.setColor(UIColor::title_txt);
        snprintf(tmp, sizeof(tmp), "Location: %s", _ct_target_name);
        display.setCursor(0, TOP_BAR_H + 6);
        display.printWordWrap(tmp, display.width());
        int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
        if (_ct_gps_done) {
          ContactCache* cc = findCache(_ct_path_key);
          display.setColor(UIColor::secondary_txt);
          if (cc && cc->has_gps) {
            snprintf(tmp, sizeof(tmp), "%.5f, %.5f", cc->gps_lat, cc->gps_lon);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextEllipsized(0, cy, display.width(), tmp);
            if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height()) {
              display.setColor(UIColor::primary_txt);
              display.drawTextCentered(display.width() / 2, cy + 10, "ENTER to navigate");
            }
          } else {
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextEllipsized(0, cy, display.width(), "No GPS data");
          }
        } else if (_ct_gps_no_fix) {
          display.setColor(UIColor::secondary_txt);
          if (cy >= TOP_BAR_H && cy < display.height())
            display.drawTextCentered(display.width() / 2, cy, "No GPS fix");
        } else {
          display.setColor(UIColor::secondary_txt);
          if (cy >= TOP_BAR_H && cy < display.height())
            display.drawTextCentered(display.width() / 2, cy, "Requesting...");
          if (millis() > _ct_gps_timeout) {
            _ct_gps_pending = false;
            reselectContact(_ct_target_name);
            _ct_action = true;
            _task->showAlert("Location timeout", 1200);
          }
        }
      } else if (_ct_ping_pending || _ct_ping_done) {
        display.setColor(UIColor::title_txt);
        snprintf(tmp, sizeof(tmp), "Ping: %s", _ct_target_name);
        display.setCursor(0, TOP_BAR_H + 6);
        display.printWordWrap(tmp, display.width());
        int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
        if (_ct_ping_done) {
          display.setColor(UIColor::primary_txt);
          snprintf(tmp, sizeof(tmp), "RTT: %lums", (unsigned long)_ct_ping_latency);
          if (cy >= TOP_BAR_H && cy < display.height())
            display.drawTextEllipsized(0, cy, display.width(), tmp);
          snprintf(tmp, sizeof(tmp), "SNR there: %.1fdB", _ct_ping_snr_there);
          if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
            display.drawTextEllipsized(0, cy + 10, display.width(), tmp);
          snprintf(tmp, sizeof(tmp), "SNR back: %.1fdB", _ct_ping_snr_back);
          if (cy + 20 >= TOP_BAR_H && cy + 20 < display.height())
            display.drawTextEllipsized(0, cy + 20, display.width(), tmp);
        } else {
          display.setColor(UIColor::secondary_txt);
          if (cy >= TOP_BAR_H && cy < display.height())
            display.drawTextCentered(display.width() / 2, cy, "Pinging...");
          if (millis() > _ct_ping_timeout) {
            _ct_ping_pending = false;
            reselectContact(_ct_target_name);
            _ct_action = true;
            _task->showAlert("Ping timeout", 1200);
          }
        }
      } else if (_ct_status_pending || _ct_status_done) {
        display.setColor(UIColor::title_txt);
        snprintf(tmp, sizeof(tmp), "Status: %s", _ct_target_name);
        display.setCursor(0, TOP_BAR_H + 6);
        display.printWordWrap(tmp, display.width());
        int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
        if (_ct_status_done) {
          ContactCache* cc = findCache(_ct_path_key);
          display.setColor(UIColor::secondary_txt);
          if (cc && cc->has_status) {
            uint32_t up = cc->uptime_secs;
            uint32_t d = up / 86400; uint32_t h = (up % 86400) / 3600; uint32_t m = (up % 3600) / 60;
            if (d > 0)
              snprintf(tmp, sizeof(tmp), "Up: %lud %luh %lum", d, h, m);
            else
              snprintf(tmp, sizeof(tmp), "Up: %luh %lum", h, m);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextEllipsized(0, cy, display.width(), tmp);
            snprintf(tmp, sizeof(tmp), "Power: %umV", cc->batt_mv);
            if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
              display.drawTextEllipsized(0, cy + 10, display.width(), tmp);
          } else {
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextEllipsized(0, cy, display.width(), "No data");
          }
        } else {
          display.setColor(UIColor::secondary_txt);
          if (cy >= TOP_BAR_H && cy < display.height())
            display.drawTextCentered(display.width() / 2, cy, "Waiting...");
          if (millis() > _ct_status_timeout) {
            _ct_status_pending = false;
            reselectContact(_ct_target_name);
            _ct_action = true;
            _task->showAlert("Status timeout", 1200);
          }
        }
      } else if (_ct_telem_pending || _ct_telem_done) {
        display.setColor(UIColor::title_txt);
        snprintf(tmp, sizeof(tmp), "Telemetry: %s", _ct_target_name);
        display.setCursor(0, TOP_BAR_H + 6);
        display.printWordWrap(tmp, display.width());
        int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
        if (_ct_telem_done) {
          ContactCache* cc = findCache(_ct_path_key);
          display.setColor(UIColor::secondary_txt);
          if (cc && cc->has_telem) {
            snprintf(tmp, sizeof(tmp), "Batt: %.2fV", cc->voltage);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextEllipsized(0, cy, display.width(), tmp);
            if (cc->temperature > -274) {
              snprintf(tmp, sizeof(tmp), "Temp: %.1fC", cc->temperature);
              if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
                display.drawTextEllipsized(0, cy + 10, display.width(), tmp);
            }
          } else {
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextEllipsized(0, cy, display.width(), "No data");
          }
        } else {
          display.setColor(UIColor::secondary_txt);
          if (cy >= TOP_BAR_H && cy < display.height())
            display.drawTextCentered(display.width() / 2, cy, "Waiting...");
          if (millis() > _ct_telem_timeout) {
            _ct_telem_pending = false;
            reselectContact(_ct_target_name);
            _ct_action = true;
            _task->showAlert("Telem timeout", 1200);
          }
        }
      } else if (_ct_path_pending) {
        // Path discovery in progress
        display.setColor(UIColor::title_txt);
        snprintf(tmp, sizeof(tmp), "Finding: %s", _ct_target_name);
        display.setCursor(0, TOP_BAR_H + 6);
        display.printWordWrap(tmp, display.width());
        int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
        if (_ct_path_found) {
          ContactCache* cc = findCache(_ct_path_key);
          if (cc && cc->has_path_info) {
            if (cc->path_hops > 0) {
              snprintf(tmp, sizeof(tmp), "Found! %d hops", cc->path_hops);
              display.setColor(UIColor::title_txt);
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextEllipsized(0, cy, display.width(), tmp);
              // Hop hex chain
              char hops[48] = "";
              int pos = 0;
              uint8_t cphs = cc->path_hash_size > 0 ? cc->path_hash_size : 1;
              for (int h = 0; h < cc->path_hops && pos < 44; h++) {
                pos += snprintf(hops + pos, sizeof(hops) - pos, "%s%02X", h > 0 ? " " : "", cc->path[h * cphs]);
              }
              display.setColor(UIColor::secondary_txt);
              if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
                display.drawTextEllipsized(0, cy + 10, display.width(), hops);
              float snr_f = (float)cc->snr_x4 / 4.0f;
              snprintf(tmp, sizeof(tmp), "RSSI:%d SNR:%.1f", cc->rssi, snr_f);
              if (cy + 20 >= TOP_BAR_H && cy + 20 < display.height())
                display.drawTextEllipsized(0, cy + 20, display.width(), tmp);
            } else {
              display.setColor(UIColor::title_txt);
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextEllipsized(0, cy, display.width(), "Found! Direct");
              float snr_f = (float)cc->snr_x4 / 4.0f;
              snprintf(tmp, sizeof(tmp), "RSSI:%d SNR:%.1f", cc->rssi, snr_f);
              display.setColor(UIColor::secondary_txt);
              if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
                display.drawTextEllipsized(0, cy + 10, display.width(), tmp);
            }
          } else {
            display.setColor(UIColor::title_txt);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextCentered(display.width() / 2, cy, "Path updated!");
          }
        } else {
          display.setColor(UIColor::secondary_txt);
          if (cy >= TOP_BAR_H && cy < display.height())
            display.drawTextCentered(display.width() / 2, cy, "Searching...");
          if (millis() > _ct_path_timeout) {
            _ct_path_pending = false;
            reselectContact(_ct_target_name);
            _ct_action = true;
            _task->showAlert("No path found", 1200);
          }
        }
      } else if (_ct_action) {
        // Contact detail + action menu
        ContactInfo ci;
        if (getContactByKey(_ct_action_key, ci)) {
          display.setColor(UIColor::title_txt);
          char ct_hdr[48];
          snprintf(ct_hdr, sizeof(ct_hdr), "<%02X> %s", ci.id.pub_key[0], ci.name);
          display.drawTextEllipsized(0, TOP_BAR_H, display.width(), ct_hdr);

          // Build combined list: actions first, then cached info lines
          const char* items[14];
          bool item_is_action[14];
          int item_count = 0;

          // Actions
          if (ci.type == ADV_TYPE_CHAT) {
            items[item_count] = "Send DM"; item_is_action[item_count++] = true;
            items[item_count] = "Find Path"; item_is_action[item_count++] = true;
            items[item_count] = "Telemetry"; item_is_action[item_count++] = true;
#if ENV_INCLUDE_GPS == 1
            items[item_count] = "Send GPS"; item_is_action[item_count++] = true;
            items[item_count] = "Req Location"; item_is_action[item_count++] = true;
#endif
          } else if (ci.type == ADV_TYPE_REPEATER) {
            items[item_count] = "Ping"; item_is_action[item_count++] = true;
            items[item_count] = "Find Path"; item_is_action[item_count++] = true;
            items[item_count] = "Telemetry"; item_is_action[item_count++] = true;
            items[item_count] = "Status"; item_is_action[item_count++] = true;
          } else {
            items[item_count] = "Find Path"; item_is_action[item_count++] = true;
            items[item_count] = "Telemetry"; item_is_action[item_count++] = true;
          }
#if ENV_INCLUDE_GPS == 1
          {
            // Show Navigate if contact has GPS (from advert or telemetry cache)
            ContactCache* ncc = findCache(ci.id.pub_key);
            bool has_advert_gps = (ci.gps_lat != 0 || ci.gps_lon != 0);
            bool has_cached_gps = (ncc && ncc->has_gps);
            if (has_advert_gps || has_cached_gps) {
              items[item_count] = "Navigate"; item_is_action[item_count++] = true;
            }
          }
#endif
          _ct_action_count = item_count;  // number of selectable actions

          // Cached info lines (not selectable)
          static char info_lines[6][40];

          // Last heard
          {
            uint32_t now = the_mesh.getRTCClock()->getCurrentTime();
            if (ci.lastmod > 0 && now >= ci.lastmod) {
              uint32_t ago = now - ci.lastmod;
              if (ago < 60) snprintf(info_lines[5], sizeof(info_lines[5]), "Heard: %lus ago", (unsigned long)ago);
              else if (ago < 3600) snprintf(info_lines[5], sizeof(info_lines[5]), "Heard: %lum ago", (unsigned long)(ago / 60));
              else if (ago < 86400) snprintf(info_lines[5], sizeof(info_lines[5]), "Heard: %luh ago", (unsigned long)(ago / 3600));
              else snprintf(info_lines[5], sizeof(info_lines[5]), "Heard: %lud ago", (unsigned long)(ago / 86400));
            } else {
              strcpy(info_lines[5], "Heard: never");
            }
            items[item_count] = info_lines[5]; item_is_action[item_count++] = false;
          }
          ContactCache* cc = findCache(ci.id.pub_key);
          if (cc && cc->has_path_info) {
            if (cc->path_hops > 0) {
              char hops[24] = "";
              int pos = 0;
              uint8_t cphs = cc->path_hash_size > 0 ? cc->path_hash_size : 1;
              for (int h = 0; h < cc->path_hops && pos < 20; h++) {
                pos += snprintf(hops + pos, sizeof(hops) - pos, "%s%02X", h > 0 ? " " : "", cc->path[h * cphs]);
              }
              snprintf(info_lines[0], sizeof(info_lines[0]), "Path: %s", hops);
            } else {
              strcpy(info_lines[0], "Path: Direct");
            }
            items[item_count] = info_lines[0]; item_is_action[item_count++] = false;
            float snr_f = (float)cc->snr_x4 / 4.0f;
            snprintf(info_lines[1], sizeof(info_lines[1]), "RSSI:%d SNR:%.1f", cc->rssi, snr_f);
            items[item_count] = info_lines[1]; item_is_action[item_count++] = false;
          }
          if (cc && cc->has_telem) {
            if (cc->temperature > -274) {
              snprintf(info_lines[2], sizeof(info_lines[2]), "%.2fV  %.1fC", cc->voltage, cc->temperature);
            } else {
              snprintf(info_lines[2], sizeof(info_lines[2]), "Batt: %.2fV", cc->voltage);
            }
            items[item_count] = info_lines[2]; item_is_action[item_count++] = false;
          }
          if (cc && cc->has_status) {
            uint32_t up = cc->uptime_secs;
            uint32_t d = up / 86400; uint32_t h = (up % 86400) / 3600; uint32_t m = (up % 3600) / 60;
            if (d > 0)
              snprintf(info_lines[3], sizeof(info_lines[3]), "Up: %lud %luh %lum", d, h, m);
            else
              snprintf(info_lines[3], sizeof(info_lines[3]), "Up: %luh %lum", h, m);
            items[item_count] = info_lines[3]; item_is_action[item_count++] = false;
            snprintf(info_lines[4], sizeof(info_lines[4]), "RPwr: %umV", cc->batt_mv);
            items[item_count] = info_lines[4]; item_is_action[item_count++] = false;
          }

          if (_ct_action_sel >= _ct_action_count && _ct_action_count > 0)
            _ct_action_sel = _ct_action_count - 1;
          if (_ct_detail_scroll > item_count - 1 && item_count > 0)
            _ct_detail_scroll = item_count - 1;

          int visible = 4;
          int y = TOP_BAR_H + 10;
          for (int i = _ct_detail_scroll; i < _ct_detail_scroll + visible && i < item_count; i++, y += 10) {
            if (item_is_action[i] && i == _ct_action_sel) {
              display.setColor(UIColor::title_txt);
              display.setCursor(0, y);
              display.print(">");
            }
            display.setColor(item_is_action[i] && i == _ct_action_sel ? UIColor::title_txt :
                           item_is_action[i] ? UIColor::secondary_txt : UIColor::secondary_txt);
            display.drawTextEllipsized(8, y, display.width() - 8, items[i]);
          }
        }
      } else {
        // Contact list
        rebuildContactsSorted();
        display.setColor(UIColor::title_txt);
        const char* filter_name = _ct_filter == 0 ? "All" : _ct_filter == 1 ? "Contacts" : "Repeaters";
        snprintf(tmp, sizeof(tmp), "-- %s (%d) --", filter_name, _ct_count);
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, tmp);

        if (_ct_count == 0) {
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(display.width() / 2, TOP_BAR_H + 22, "No contacts");
        } else {
          int visible = 4;
          int scroll_top = 0;
          if (_ct_sel >= visible) scroll_top = _ct_sel - visible + 1;
          if (scroll_top > _ct_count - visible) scroll_top = _ct_count - visible;
          if (scroll_top < 0) scroll_top = 0;

          int y = TOP_BAR_H + 10;
          for (int v = scroll_top; v < scroll_top + visible && v < _ct_count; v++, y += 10) {
            ContactInfo ci;
            if (the_mesh.getSavedContact(_ct_sorted[v], ci)) {
              if (v == _ct_sel && !_sb_active) {
                display.setColor(UIColor::title_txt);
                display.setCursor(0, y);
                display.print(">");
              }
              display.setColor(v == _ct_sel ? UIColor::title_txt : UIColor::secondary_txt);
              // Hash prefix
              uint8_t hash = ci.id.pub_key[0];
              char prefix[8];
              snprintf(prefix, sizeof(prefix), "<%02X>", hash);
              display.setCursor(8, y);
              display.print(prefix);
              int prefix_w = display.getTextWidth(prefix);
              // Name with suffix
              char line[48];
              bool is_fav = (ci.flags & 0x01) != 0;
              char suffix[12] = "";
              // out_path_len is the encoded path_len byte; decode to a real hop count
              // (>0 = hops, 0 = direct, <0 = unknown/flood).
              int ci_hops = decodeOutPathHops(ci.out_path_len);
              if (ci.type == ADV_TYPE_REPEATER) {
                if (ci_hops > 0) snprintf(suffix, sizeof(suffix), "R:%d", ci_hops);
                else if (ci_hops == 0) strcpy(suffix, "R:D");
                else strcpy(suffix, "R:?");
              } else if (ci.type == ADV_TYPE_ROOM) {
                strcpy(suffix, "Rm");
              } else if (ci.type == ADV_TYPE_SENSOR) {
                strcpy(suffix, "S");
              } else {
                if (ci_hops > 0) snprintf(suffix, sizeof(suffix), "%d", ci_hops);
                else if (ci_hops == 0) strcpy(suffix, "D");
                else strcpy(suffix, "?");
              }
              snprintf(line, sizeof(line), "%s%s [%s]", is_fav ? "*" : "", ci.name, suffix);
              // Compute contact staleness from lastmod
              char age_buf[8] = "";
              if (ci.lastmod > 0) {
                int secs = _rtc->getCurrentTime() - ci.lastmod;
                if (secs < 0) secs = 0;
                if (secs < 60) { snprintf(age_buf, sizeof(age_buf), "%ds", secs); _needs_fast_refresh = true; }
                else if (secs < 3600) snprintf(age_buf, sizeof(age_buf), "%dm", secs / 60);
                else if (secs < 86400) snprintf(age_buf, sizeof(age_buf), "%dh", secs / 3600);
                else snprintf(age_buf, sizeof(age_buf), "%dd", secs / 86400);
              }
              int age_w = age_buf[0] ? display.getTextWidth(age_buf) + 4 : 0;
              int name_x = 8 + prefix_w + 2;
              int name_avail = display.width() - name_x - age_w;
              // Truncate name if needed (no ellipsis)
              display.setCursor(name_x, y);
              if (display.getTextWidth(line) <= name_avail) {
                display.print(line);
              } else {
                // Print chars that fit
                char trunc[48];
                strncpy(trunc, line, sizeof(trunc));
                trunc[sizeof(trunc) - 1] = '\0';
                int len = strlen(trunc);
                while (len > 0 && display.getTextWidth(trunc) > name_avail) {
                  trunc[--len] = '\0';
                }
                display.print(trunc);
              }
              if (age_buf[0]) {
                display.setCursor(display.width() - display.getTextWidth(age_buf) - 1, y);
                display.print(age_buf);
              }
            }
          }
        }
      }
    } else if (_page == HomePage::NEARBY) {
      display.setTextSize(1);
      // Reuse the same pending sub-state rendering as contacts page
      if (_ct_path_pending || _ct_path_found ||
          _ct_telem_pending || _ct_telem_done ||
          _ct_status_pending || _ct_status_done ||
          _ct_ping_pending || _ct_ping_done ||
          _ct_gps_pending || _ct_gps_done || _ct_gps_no_fix) {
        // Render pending sub-states (same as contacts page)
        if (_ct_gps_pending || _ct_gps_done || _ct_gps_no_fix) {
          display.setColor(UIColor::title_txt);
          snprintf(tmp, sizeof(tmp), "Location: %s", _ct_target_name);
          display.setCursor(0, TOP_BAR_H + 6);
          display.printWordWrap(tmp, display.width());
          int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
          if (_ct_gps_done) {
            ContactCache* cc = findCache(_ct_path_key);
            display.setColor(UIColor::secondary_txt);
            if (cc && cc->has_gps) {
              snprintf(tmp, sizeof(tmp), "%.5f, %.5f", cc->gps_lat, cc->gps_lon);
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextEllipsized(0, cy, display.width(), tmp);
              if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height()) {
                display.setColor(UIColor::primary_txt);
                display.drawTextCentered(display.width() / 2, cy + 10, "ENTER to navigate");
              }
            } else {
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextEllipsized(0, cy, display.width(), "No GPS data");
            }
          } else if (_ct_gps_no_fix) {
            display.setColor(UIColor::secondary_txt);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextCentered(display.width() / 2, cy, "No GPS fix");
          } else {
            display.setColor(UIColor::secondary_txt);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextCentered(display.width() / 2, cy, "Requesting...");
            if (millis() > _ct_gps_timeout) { _ct_gps_pending = false; _scan_action = true; _task->showAlert("Location timeout", 1200); }
          }
        } else if (_ct_ping_pending || _ct_ping_done) {
          display.setColor(UIColor::title_txt);
          snprintf(tmp, sizeof(tmp), "Ping: %s", _ct_target_name);
          display.setCursor(0, TOP_BAR_H + 6);
          display.printWordWrap(tmp, display.width());
          int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
          if (_ct_ping_done) {
            display.setColor(UIColor::primary_txt);
            snprintf(tmp, sizeof(tmp), "RTT: %lums", (unsigned long)_ct_ping_latency);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextEllipsized(0, cy, display.width(), tmp);
            snprintf(tmp, sizeof(tmp), "SNR there: %.1fdB", _ct_ping_snr_there);
            if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
              display.drawTextEllipsized(0, cy + 10, display.width(), tmp);
            snprintf(tmp, sizeof(tmp), "SNR back: %.1fdB", _ct_ping_snr_back);
            if (cy + 20 >= TOP_BAR_H && cy + 20 < display.height())
              display.drawTextEllipsized(0, cy + 20, display.width(), tmp);
          } else {
            display.setColor(UIColor::secondary_txt);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextCentered(display.width() / 2, cy, "Pinging...");
            if (millis() > _ct_ping_timeout) { _ct_ping_pending = false; _scan_action = true; _task->showAlert("Ping timeout", 1200); }
          }
        } else if (_ct_status_pending || _ct_status_done) {
          display.setColor(UIColor::title_txt);
          snprintf(tmp, sizeof(tmp), "Status: %s", _ct_target_name);
          display.setCursor(0, TOP_BAR_H + 6);
          display.printWordWrap(tmp, display.width());
          int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
          if (_ct_status_done) {
            ContactCache* cc = findCache(_ct_path_key);
            display.setColor(UIColor::secondary_txt);
            if (cc && cc->has_status) {
              uint32_t up = cc->uptime_secs;
              uint32_t d = up / 86400; uint32_t h = (up % 86400) / 3600; uint32_t m = (up % 3600) / 60;
              if (d > 0) snprintf(tmp, sizeof(tmp), "Up: %lud %luh %lum", d, h, m);
              else snprintf(tmp, sizeof(tmp), "Up: %luh %lum", h, m);
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextEllipsized(0, cy, display.width(), tmp);
              snprintf(tmp, sizeof(tmp), "Power: %umV", cc->batt_mv);
              if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
                display.drawTextEllipsized(0, cy + 10, display.width(), tmp);
            } else {
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextEllipsized(0, cy, display.width(), "No data");
            }
          } else {
            display.setColor(UIColor::secondary_txt);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextCentered(display.width() / 2, cy, "Waiting...");
            if (millis() > _ct_status_timeout) { _ct_status_pending = false; _scan_action = true; _task->showAlert("Status timeout", 1200); }
          }
        } else if (_ct_telem_pending || _ct_telem_done) {
          display.setColor(UIColor::title_txt);
          snprintf(tmp, sizeof(tmp), "Telemetry: %s", _ct_target_name);
          display.setCursor(0, TOP_BAR_H + 6);
          display.printWordWrap(tmp, display.width());
          int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
          if (_ct_telem_done) {
            ContactCache* cc = findCache(_ct_path_key);
            display.setColor(UIColor::secondary_txt);
            if (cc && cc->has_telem) {
              snprintf(tmp, sizeof(tmp), "Batt: %.2fV", cc->voltage);
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextEllipsized(0, cy, display.width(), tmp);
              if (cc->temperature > -274) {
                snprintf(tmp, sizeof(tmp), "Temp: %.1fC", cc->temperature);
                if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
                  display.drawTextEllipsized(0, cy + 10, display.width(), tmp);
              }
            } else {
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextEllipsized(0, cy, display.width(), "No data");
            }
          } else {
            display.setColor(UIColor::secondary_txt);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextCentered(display.width() / 2, cy, "Waiting...");
            if (millis() > _ct_telem_timeout) { _ct_telem_pending = false; _scan_action = true; _task->showAlert("Telem timeout", 1200); }
          }
        } else if (_ct_path_pending) {
          display.setColor(UIColor::title_txt);
          snprintf(tmp, sizeof(tmp), "Finding: %s", _ct_target_name);
          display.setCursor(0, TOP_BAR_H + 6);
          display.printWordWrap(tmp, display.width());
          int cy = TOP_BAR_H + 6 + getTextLines(display, tmp, display.width()) * 10 - _ct_detail_scroll * 10;
          if (_ct_path_found) {
            ContactCache* cc = findCache(_ct_path_key);
            if (cc && cc->has_path_info) {
              if (cc->path_hops > 0) {
                snprintf(tmp, sizeof(tmp), "Found! %d hops", cc->path_hops);
                display.setColor(UIColor::title_txt);
                if (cy >= TOP_BAR_H && cy < display.height())
                  display.drawTextEllipsized(0, cy, display.width(), tmp);
              } else {
                display.setColor(UIColor::title_txt);
                if (cy >= TOP_BAR_H && cy < display.height())
                  display.drawTextEllipsized(0, cy, display.width(), "Found! Direct");
              }
              float snr_f = (float)cc->snr_x4 / 4.0f;
              snprintf(tmp, sizeof(tmp), "RSSI:%d SNR:%.1f", cc->rssi, snr_f);
              display.setColor(UIColor::secondary_txt);
              if (cy + 10 >= TOP_BAR_H && cy + 10 < display.height())
                display.drawTextEllipsized(0, cy + 10, display.width(), tmp);
            } else {
              display.setColor(UIColor::title_txt);
              if (cy >= TOP_BAR_H && cy < display.height())
                display.drawTextCentered(display.width() / 2, cy, "Path updated!");
            }
          } else {
            display.setColor(UIColor::secondary_txt);
            if (cy >= TOP_BAR_H && cy < display.height())
              display.drawTextCentered(display.width() / 2, cy, "Searching...");
            if (millis() > _ct_path_timeout) { _ct_path_pending = false; _scan_action = true; _task->showAlert("No path found", 1200); }
          }
        }
      } else if (_scan_action) {
        // Action menu for selected scan result
        ScanResult& sr = _scan_results[_scan_sel];
        display.setColor(UIColor::title_txt);
        char sr_hdr[48];
        snprintf(sr_hdr, sizeof(sr_hdr), "<%02X> %s", sr.pub_key[0], sr.name);
        display.drawTextEllipsized(0, TOP_BAR_H, display.width(), sr_hdr);

        const char* items[12];
        bool item_is_action[12];
        int item_count = 0;

        if (sr.in_contacts) {
          if (sr.node_type == ADV_TYPE_REPEATER) {
            items[item_count] = "Ping"; item_is_action[item_count++] = true;
          }
          items[item_count] = "Find Path"; item_is_action[item_count++] = true;
          items[item_count] = "Telemetry"; item_is_action[item_count++] = true;
          if (sr.node_type == ADV_TYPE_REPEATER) {
            items[item_count] = "Status"; item_is_action[item_count++] = true;
          }
#if ENV_INCLUDE_GPS == 1
          {
            ContactInfo ci;
            if (getContactByKey(sr.pub_key, ci)) {
              ContactCache* ncc = findCache(ci.id.pub_key);
              bool has_gps = (ci.gps_lat != 0 || ci.gps_lon != 0) || (ncc && ncc->has_gps);
              if (has_gps) {
                items[item_count] = "Navigate"; item_is_action[item_count++] = true;
              }
            }
          }
#endif
        }
        _scan_action_count = item_count;

        // Info lines (always shown)
        static char scan_info[4][40];
        float snr_f = (float)sr.snr_x4 / 4.0f;
        snprintf(scan_info[0], sizeof(scan_info[0]), "SNR: %.1f dB", snr_f);
        items[item_count] = scan_info[0]; item_is_action[item_count++] = false;
        snprintf(scan_info[1], sizeof(scan_info[1]), "RSSI: %d dBm", sr.rssi);
        items[item_count] = scan_info[1]; item_is_action[item_count++] = false;
        snprintf(scan_info[2], sizeof(scan_info[2]), "Hops: %d", sr.path_len);
        items[item_count] = scan_info[2]; item_is_action[item_count++] = false;
        snprintf(scan_info[3], sizeof(scan_info[3]), "Type: %s", sr.node_type == ADV_TYPE_REPEATER ? "Repeater" : "Sensor");
        items[item_count] = scan_info[3]; item_is_action[item_count++] = false;

        // Cached info from contacts
        if (sr.in_contacts) {
          ContactCache* cc = findCache(sr.pub_key);
          static char scan_cache_info[4][40];
          if (cc && cc->has_path_info) {
            snprintf(scan_cache_info[0], sizeof(scan_cache_info[0]), "Path RSSI:%d SNR:%.1f", cc->rssi, (float)cc->snr_x4 / 4.0f);
            items[item_count] = scan_cache_info[0]; item_is_action[item_count++] = false;
          }
          if (cc && cc->has_telem) {
            snprintf(scan_cache_info[1], sizeof(scan_cache_info[1]), "Batt: %.2fV", cc->voltage);
            items[item_count] = scan_cache_info[1]; item_is_action[item_count++] = false;
          }
          if (cc && cc->has_status) {
            uint32_t up = cc->uptime_secs;
            uint32_t d = up / 86400; uint32_t h = (up % 86400) / 3600; uint32_t m = (up % 3600) / 60;
            if (d > 0)
              snprintf(scan_cache_info[2], sizeof(scan_cache_info[2]), "Up: %lud %luh %lum", d, h, m);
            else
              snprintf(scan_cache_info[2], sizeof(scan_cache_info[2]), "Up: %luh %lum", h, m);
            items[item_count] = scan_cache_info[2]; item_is_action[item_count++] = false;
          }
        }

        if (_scan_action_sel >= _scan_action_count && _scan_action_count > 0)
          _scan_action_sel = _scan_action_count - 1;
        if (_scan_detail_scroll > item_count - 1 && item_count > 0)
          _scan_detail_scroll = item_count - 1;

        int visible = 4;
        int y = TOP_BAR_H + 10;
        for (int i = _scan_detail_scroll; i < _scan_detail_scroll + visible && i < item_count; i++, y += 10) {
          if (item_is_action[i] && i == _scan_action_sel) {
            display.setColor(UIColor::title_txt);
            display.setCursor(0, y);
            display.print(">");
          }
          display.setColor(item_is_action[i] && i == _scan_action_sel ? UIColor::title_txt : UIColor::secondary_txt);
          display.drawTextEllipsized(8, y, display.width() - 8, items[i]);
        }
      } else {
        // Scan result list
        display.setColor(UIColor::title_txt);
        snprintf(tmp, sizeof(tmp), "-- Nearby (%d) --", _scan_count);
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, tmp);

        if (_scan_count == 0) {
          display.setColor(UIColor::secondary_txt);
          if (_scan_active) {
            display.drawTextCentered(display.width() / 2, TOP_BAR_H + 22, "Scanning...");
            if (millis() > _scan_timeout) {
              _scan_active = false;
              _scan_tag = 0;
            }
          } else if (_scan_tag != 0) {
            display.drawTextCentered(display.width() / 2, TOP_BAR_H + 22, "No results");
            display.drawTextCentered(display.width() / 2, TOP_BAR_H + 34, "RIGHT to rescan");
          } else {
            display.drawTextCentered(display.width() / 2, TOP_BAR_H + 22, "ENTER to scan");
          }
        } else {
          // Check scan timeout
          if (_scan_active && millis() > _scan_timeout) {
            _scan_active = false;
          }

          int visible = 4;
          int scroll_top = 0;
          if (_scan_sel >= visible) scroll_top = _scan_sel - visible + 1;
          if (scroll_top > _scan_count - visible) scroll_top = _scan_count - visible;
          if (scroll_top < 0) scroll_top = 0;

          int y = TOP_BAR_H + 10;
          for (int v = scroll_top; v < scroll_top + visible && v < _scan_count; v++, y += 10) {
            ScanResult& sr = _scan_results[v];
            if (v == _scan_sel && !_sb_active) {
              display.setColor(UIColor::title_txt);
              display.setCursor(0, y);
              display.print(">");
            }
            display.setColor(v == _scan_sel ? UIColor::title_txt : UIColor::secondary_txt);
            char line[48];
            float snr_f = (float)sr.snr_x4 / 4.0f;
            snprintf(line, sizeof(line), "<%02X> %s %.1f", sr.pub_key[0], sr.name, snr_f);
            display.drawTextEllipsized(8, y, display.width() - 8, line);
          }

          if (_scan_active) {
            display.setColor(UIColor::secondary_txt);
            display.setCursor(display.width() - 18, TOP_BAR_H);
            display.print("...");
          }
        }
      }
    } else if (_page == HomePage::SIGNALS) {
      display.setTextSize(1);
      if (_sig_action && _task->_signal_count > 0 && _sig_sel < _task->_signal_count) {
        // Action menu for selected signal
        DigitainoUI::SignalEntry& se = _task->_signals[_sig_sel];
        // Build the captured hash hex (up to id_len bytes) for the header
        char sig_hash_hex[9];
        {
          uint8_t hlen = (se.id_len >= 1 && se.id_len <= 4) ? se.id_len : 1;
          int hp = 0;
          for (uint8_t b = 0; b < hlen; b++) {
            uint8_t hb = (se.id_len >= 1) ? se.id_hash[b] : se.id;
            hp += snprintf(sig_hash_hex + hp, sizeof(sig_hash_hex) - hp, "%02X", hb);
          }
        }
        char rpt_name_buf[32];
        const char* rpt_name = resolveSignalName(se, rpt_name_buf, sizeof(rpt_name_buf));
        if (rpt_name && rpt_name[0]) {
          snprintf(tmp, sizeof(tmp), "<%s> %s", sig_hash_hex, rpt_name);
        } else {
          snprintf(tmp, sizeof(tmp), "<%s> Signal", sig_hash_hex);
        }
        display.setColor(UIColor::title_txt);
        display.drawTextEllipsized(0, TOP_BAR_H, display.width(), tmp);

        const char* items[9];
        bool item_is_action[9];
        int item_count = 0;
        items[item_count] = "Ping"; item_is_action[item_count++] = true;
        items[item_count] = "Delete"; item_is_action[item_count++] = true;
        items[item_count] = _task->isWatchedSignal(se) ? "Unwatch" : "Watch";
        item_is_action[item_count++] = true;

        static char sig_info[5][40];
        float rx_f = (float)se.rx_snr_x4 / 4.0f;
        if (se.has_rx) snprintf(sig_info[0], sizeof(sig_info[0]), "RX: %.1f dB", rx_f);
        else snprintf(sig_info[0], sizeof(sig_info[0]), "RX: ?");
        items[item_count] = sig_info[0]; item_is_action[item_count++] = false;

        if (se.has_tx) {
          float tx_f = (float)se.tx_snr_x4 / 4.0f;
          snprintf(sig_info[1], sizeof(sig_info[1]), "TX: %.1f dB", tx_f);
        } else if (se.tx_failed) {
          snprintf(sig_info[1], sizeof(sig_info[1]), "TX: FAILED");
        } else {
          snprintf(sig_info[1], sizeof(sig_info[1]), "TX: ?");
        }
        items[item_count] = sig_info[1]; item_is_action[item_count++] = false;

        snprintf(sig_info[2], sizeof(sig_info[2]), "Pkts: %u rx / %u tx", se.rx_count, se.tx_count);
        items[item_count] = sig_info[2]; item_is_action[item_count++] = false;

        if (se.last_rtt_ms > 0)
          snprintf(sig_info[3], sizeof(sig_info[3]), "RTT: %lums", (unsigned long)se.last_rtt_ms);
        else
          snprintf(sig_info[3], sizeof(sig_info[3]), "RTT: ?");
        items[item_count] = sig_info[3]; item_is_action[item_count++] = false;

        unsigned long age_s = (millis() - se.last_heard) / 1000;
        if (age_s < 60) snprintf(sig_info[4], sizeof(sig_info[4]), "Age: %lus", age_s);
        else snprintf(sig_info[4], sizeof(sig_info[4]), "Age: %lum", age_s / 60);
        items[item_count] = sig_info[4]; item_is_action[item_count++] = false;

        if (_sig_action_sel >= 3) _sig_action_sel = 2;
        int max_scroll = item_count > 4 ? item_count - 4 : 0;
        if (_sig_detail_scroll > max_scroll) _sig_detail_scroll = max_scroll;

        int y = TOP_BAR_H + 10;
        for (int i = _sig_detail_scroll; i < item_count && y < 64; i++, y += 10) {
          if (item_is_action[i] && i == _sig_action_sel) {
            display.setColor(UIColor::title_txt);
            display.setCursor(0, y);
            display.print(">");
          }
          display.setColor(item_is_action[i] && i == _sig_action_sel ? UIColor::title_txt : UIColor::secondary_txt);
          display.drawTextEllipsized(8, y, display.width() - 8, items[i]);
        }
      } else {
        // Signal list
        display.setColor(UIColor::title_txt);
        snprintf(tmp, sizeof(tmp), "-- Signals (%d) --", _task->_signal_count);
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, tmp);

        if (_task->_signal_count == 0) {
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(display.width() / 2, TOP_BAR_H + 22, "No signals yet");
        } else {
          // Sort by the shared canonical order (best first) — matches the app + status bar
          for (int i = 1; i < _task->_signal_count; i++) {
            DigitainoUI::SignalEntry tmp_se = _task->_signals[i];
            int j = i - 1;
            while (j >= 0 && _task->signalRanksAbove(tmp_se, _task->_signals[j])) {
              _task->_signals[j + 1] = _task->_signals[j];
              j--;
            }
            _task->_signals[j + 1] = tmp_se;
          }

          // Column positions (fixed so everything aligns)
          const int col_id   = 8;   // hex ID
          const int col_rx   = 22;  // RX arrow + bars (matches status bar order)
          const int col_tx   = 38;  // TX arrow + bars
          const int col_cnt  = 55;  // packet counts (rx/tx — matches bar order)
          const int col_age  = 90;  // age

          int visible = 4;
          int scroll_top = 0;
          if (_sig_sel >= visible) scroll_top = _sig_sel - visible + 1;
          if (scroll_top > _task->_signal_count - visible) scroll_top = _task->_signal_count - visible;
          if (scroll_top < 0) scroll_top = 0;

          int y = TOP_BAR_H + 10;
          for (int v = scroll_top; v < scroll_top + visible && v < _task->_signal_count; v++, y += 10) {
            DigitainoUI::SignalEntry& se = _task->_signals[v];
            bool sel = (v == _sig_sel);

            // Selector (hidden when status bar is focused)
            if (sel && !_sb_active) {
              display.setColor(UIColor::title_txt);
              display.setCursor(0, y);
              display.print(">");
            } else if (_task->isWatchedSignal(se)) {
              // Watched marker: small dot in the selector column
              display.setColor(UIColor::primary_txt);
              display.fillRect(2, y + 3, 2, 2);
            }

            // Hex ID
            display.setColor(sel ? UIColor::title_txt : UIColor::secondary_txt);
            snprintf(tmp, sizeof(tmp), "%02X", se.id);
            display.setCursor(col_id, y);
            display.print(tmp);

            // RX bars: down-arrow + 4 bars (drawn first, matching status bar order)
            int bars_y = y + 1;
            int bx = col_rx;
            display.setColor(UIColor::primary_txt);
            // Down arrow ▼
            display.fillRect(bx, bars_y, 3, 1);
            display.fillRect(bx + 1, bars_y + 1, 1, 1);
            bx += 4;
            if (se.has_rx) {
              int rx_bars = 0;
              float rx_snr = (float)se.rx_snr_x4 / 4.0f;
              if (rx_snr > 10) rx_bars = 4;
              else if (rx_snr > 5) rx_bars = 3;
              else if (rx_snr > 0) rx_bars = 2;
              else if (rx_snr > -10) rx_bars = 1;
              for (int b = 0; b < 4; b++) {
                int bh = 2 + b * 2;
                int bx2 = bx + b * 3;
                int by2 = bars_y + (8 - bh);
                if (b < rx_bars) {
                  display.setColor(UIColor::primary_txt);
                  display.fillRect(bx2, by2, 2, bh);
                } else {
                  display.setColor(UIColor::primary_txt);
                  display.fillRect(bx2, bars_y + 7, 2, 1);
                }
              }
            } else {
              display.setColor(UIColor::secondary_txt);
              display.setCursor(bx + 2, y);
              display.print("?");
            }

            // TX bars: up-arrow + 4 bars / X / ?
            bx = col_tx;
            display.setColor(UIColor::primary_txt);
            // Up arrow ▲
            display.fillRect(bx + 1, bars_y, 1, 1);
            display.fillRect(bx, bars_y + 1, 3, 1);
            bx += 4;
            if (se.has_tx) {
              int tx_bars = 0;
              float tx_snr = (float)se.tx_snr_x4 / 4.0f;
              if (tx_snr > 10) tx_bars = 4;
              else if (tx_snr > 5) tx_bars = 3;
              else if (tx_snr > 0) tx_bars = 2;
              else if (tx_snr > -10) tx_bars = 1;
              for (int b = 0; b < 4; b++) {
                int bh = 2 + b * 2;
                int bx2 = bx + b * 3;
                int by2 = bars_y + (8 - bh);
                if (b < tx_bars) {
                  display.setColor(UIColor::primary_txt);
                  display.fillRect(bx2, by2, 2, bh);
                } else {
                  display.setColor(UIColor::primary_txt);
                  display.fillRect(bx2, bars_y + 7, 2, 1);
                }
              }
            } else if (se.tx_failed) {
              display.setColor(UIColor::warning_txt);
              display.setCursor(bx + 2, y);
              display.print("X");
            } else {
              bool pinging = _task->_auto_ping_pending && _task->_auto_ping_current_id == se.id;
              if (!pinging || (millis() / 300) % 2) {
                display.setColor(pinging ? UIColor::title_txt : UIColor::secondary_txt);
                display.setCursor(bx + 2, y);
                display.print("?");
              }
            }

            // Packet counts (rx/tx — matches bar order), clamped to the age column
            display.setColor(sel ? UIColor::title_txt : UIColor::secondary_txt);
            snprintf(tmp, sizeof(tmp), "%u/%u", se.rx_count, se.tx_count);
            display.drawTextEllipsized(col_cnt, y, col_age - col_cnt - 2, tmp);

            // Age
            {
              unsigned long age_s = (millis() - se.last_heard) / 1000;
              if (age_s < 60) snprintf(tmp, sizeof(tmp), "%lus", age_s);
              else if (age_s < 3600) snprintf(tmp, sizeof(tmp), "%lum", age_s / 60);
              else snprintf(tmp, sizeof(tmp), "%luh", age_s / 3600);
            }
            display.setColor(sel ? UIColor::title_txt : UIColor::secondary_txt);
            display.setCursor(col_age, y);
            display.print(tmp);
          }
        }
      }
    } else if (_page == HomePage::RADIO) {
      display.setColor(UIColor::primary_txt);
      display.setTextSize(1);
      // freq / sf
      display.setCursor(0, TOP_BAR_H + 2);
      sprintf(tmp, "FQ: %06.3f   SF: %d", _node_prefs->freq, _node_prefs->sf);
      display.print(tmp);

      display.setCursor(0, TOP_BAR_H + 14);
      sprintf(tmp, "BW: %03.2f     CR: %d", _node_prefs->bw, _node_prefs->cr);
      display.print(tmp);

      // tx power: in edit mode, show ▼/▲ arrows + value + hint; blink the value
      bool blink = (millis() / 400) & 1;
      display.setCursor(0, TOP_BAR_H + 26);
      if (_radio_edit_mode && !blink) {
        // Blink off — print empty space to draw attention
        sprintf(tmp, "TX: [   dBm]  -/+");
      } else if (_radio_edit_mode) {
        sprintf(tmp, "TX: [%ddBm]  -/+", _radio_edit_power);
      } else {
        sprintf(tmp, "TX: %ddBm     ENT=edit", _node_prefs->tx_power_dbm);
      }
      display.print(tmp);
      if (_radio_edit_mode) _needs_fast_refresh = true;  // animate blink

      display.setCursor(0, TOP_BAR_H + 38);
      sprintf(tmp, "Noise floor: %d", radio_driver.getNoiseFloor());
      display.print(tmp);
    } else if (_page == HomePage::PACKETS) {
      display.setTextSize(1);
      int total = _task->_pkt_log_count;

      if (_pkt_detail && total > 0) {
        // Detail view for selected packet
        if (_pkt_sel >= total) _pkt_sel = total - 1;
        int idx = (_task->_pkt_log_next - 1 - _pkt_sel + PACKET_LOG_SIZE) % PACKET_LOG_SIZE;
        auto& pkt = _task->_pkt_log[idx];

        display.setColor(UIColor::title_txt);
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, "-- Pkt Detail --");

        // Build detail items
        char detail_items[12][24];
        uint8_t detail_count = 0;

        // Type (full name)
        {
          const char* type_full;
          switch (pkt.payload_type) {
            case 0x00: type_full = "Request"; break;
            case 0x01: type_full = "Response"; break;
            case 0x02: type_full = "Text Msg"; break;
            case 0x03: type_full = "ACK"; break;
            case 0x04: type_full = "Advert"; break;
            case 0x05: case 0x06: type_full = "Group"; break;
            case 0x07: type_full = "Anon"; break;
            case 0x08: type_full = "Path"; break;
            case 0x09: type_full = "Trace"; break;
            case 0x0A: type_full = "Multipart"; break;
            case 0x0B: type_full = "Control"; break;
            case 0x0F: type_full = "Raw"; break;
            default:   type_full = "Unknown"; break;
          }
          snprintf(detail_items[detail_count++], 24, "Type: %s", type_full);
        }

        // Route
        {
          const char* route_str;
          switch (pkt.route_type) {
            case 0x00: route_str = "Xport Flood"; break;
            case 0x01: route_str = "Flood"; break;
            case 0x02: route_str = "Direct"; break;
            default:   route_str = "Unknown"; break;
          }
          snprintf(detail_items[detail_count++], 24, "Route: %s", route_str);
        }

        // RSSI
        snprintf(detail_items[detail_count++], 24, "RSSI: %d", pkt.rssi);

        // SNR
        {
          float snr_f = (float)pkt.snr_x4 / 4.0f;
          snprintf(detail_items[detail_count++], 24, "SNR: %.1f", snr_f);
        }

        // First Hop
        snprintf(detail_items[detail_count++], 24, "Heard: %02X", pkt.first_hop);

        // Path (if path_len > 0)
        if (pkt.path_len > 0) {
          uint8_t phs = pkt.path_hash_size > 0 ? pkt.path_hash_size : 1;
          char path_buf[20];
          int pos = 0;
          for (int p = 0; p < pkt.path_len && pos < 16; p++) {
            if (p > 0) path_buf[pos++] = ' ';
            pos += snprintf(&path_buf[pos], sizeof(path_buf) - pos, "%02X", pkt.path[p * phs]);
          }
          path_buf[pos] = '\0';
          snprintf(detail_items[detail_count++], 24, "Path: %s", path_buf);
        } else {
          snprintf(detail_items[detail_count++], 24, "Path: (direct)");
        }

        // Payload size
        snprintf(detail_items[detail_count++], 24, "Payload: %d B", pkt.payload_len);

        // Age
        {
          unsigned long age_s = (millis() - pkt.timestamp) / 1000;
          if (age_s < 60) {
            snprintf(detail_items[detail_count++], 24, "Age: %lus", age_s);
            _needs_fast_refresh = true;
          } else if (age_s < 3600) {
            snprintf(detail_items[detail_count++], 24, "Age: %lum", age_s / 60);
          } else {
            snprintf(detail_items[detail_count++], 24, "Age: %luh", age_s / 3600);
          }
        }

        // Clamp scroll
        int detail_visible = 4;
        int max_scroll = (detail_count > detail_visible) ? detail_count - detail_visible : 0;
        if (_pkt_detail_scroll > max_scroll) _pkt_detail_scroll = max_scroll;

        // Render detail rows
        int y = TOP_BAR_H + 10;
        for (int i = _pkt_detail_scroll; i < _pkt_detail_scroll + detail_visible && i < detail_count; i++, y += 10) {
          display.setColor(UIColor::secondary_txt);
          display.drawTextEllipsized(0, y, display.width(), detail_items[i]);
        }

      } else {
        // List view
        display.setColor(UIColor::title_txt);
        if (total > 0) {
          snprintf(tmp, sizeof(tmp), "-- Packets %d/%d --", _pkt_sel + 1, total);
        } else {
          snprintf(tmp, sizeof(tmp), "-- Packets --");
        }
        display.drawTextCentered(display.width() / 2, TOP_BAR_H, tmp);

        if (total == 0) {
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(display.width() / 2, TOP_BAR_H + 22, "No packets yet");
        } else {
          if (_pkt_sel >= total) _pkt_sel = total - 1;
          // Show 4 visible entries, scrolled so selection is visible
          int visible = 4;
          int scroll = 0;
          if (_pkt_sel >= visible) scroll = _pkt_sel - visible + 1;
          int y = TOP_BAR_H + 10;
          for (int vi = 0; vi < visible && (scroll + vi) < total; vi++, y += 10) {
            int item = scroll + vi;
            int idx = (_task->_pkt_log_next - 1 - item + PACKET_LOG_SIZE) % PACKET_LOG_SIZE;
            auto& pkt = _task->_pkt_log[idx];
            const char* type_str;
            switch (pkt.payload_type) {
              case 0x00: type_str = "REQ"; break;
              case 0x01: type_str = "RSP"; break;
              case 0x02: type_str = "TXT"; break;
              case 0x03: type_str = "ACK"; break;
              case 0x04: type_str = "ADV"; break;
              case 0x05: case 0x06: type_str = "GRP"; break;
              case 0x07: type_str = "ANO"; break;
              case 0x08: type_str = "PTH"; break;
              case 0x09: type_str = "TRC"; break;
              case 0x0A: type_str = "MPT"; break;
              case 0x0B: type_str = "CTL"; break;
              case 0x0F: type_str = "RAW"; break;
              default:   type_str = "???"; break;
            }
            float snr_f = (float)pkt.snr_x4 / 4.0f;
            unsigned long age_s = (millis() - pkt.timestamp) / 1000;
            char age_buf[8];
            if (age_s < 60) { snprintf(age_buf, sizeof(age_buf), "%lus", age_s); _needs_fast_refresh = true; }
            else if (age_s < 3600) snprintf(age_buf, sizeof(age_buf), "%lum", age_s / 60);
            else snprintf(age_buf, sizeof(age_buf), "%luh", age_s / 3600);
            char marker = (item == _pkt_sel && !_sb_active) ? '>' : ' ';
            snprintf(tmp, sizeof(tmp), "%c%s %02X %d/%.1f %s", marker, type_str, pkt.first_hop, pkt.rssi, snr_f, age_buf);
            display.setColor(item == _pkt_sel ? UIColor::title_txt : UIColor::secondary_txt);
            display.drawTextEllipsized(0, y, display.width(), tmp);
          }
        }
      }
    } else if (_page == HomePage::ADVERT) {
      display.setColor(UIColor::primary_txt);
      display.drawXbm((display.width() - 32) / 2, TOP_BAR_H + 4, advert_icon, 32, 32);
      display.drawTextCentered(display.width() / 2, TOP_BAR_H + 40, "advert: " PRESS_LABEL);
#if ENV_INCLUDE_GPS == 1
    } else if (_page == HomePage::GPS) {
      LocationProvider* nmea = sensors.getLocationProvider();
      char buf[50];
      int y = TOP_BAR_H;
      bool gps_state = _task->getGPSState();
      uint32_t period = nmea != NULL ? nmea->getGpsPeriod() : 0;
      if (nmea != NULL && nmea->hasHardwareEnableState() && gps_state != nmea->isHardwareEnabled()) {
        strcpy(buf, gps_state ? "gps off(hw)" : "gps off(sw)");
      } else if (!gps_state) {
        strcpy(buf, "gps off");
      } else if (period == 0) {
        strcpy(buf, "gps on");
      } else {   // periodic mode ("gps period" command)
        snprintf(buf, sizeof(buf), "%s (%lum)", nmea->isActive() ? "active" : "sleep", (unsigned long)((period + 59) / 60));
      }
      display.setColor(UIColor::primary_txt);
      display.drawTextLeftAlign(0, y, buf);
      if (nmea == NULL) {
        y = y + 12;
        display.setColor(UIColor::secondary_txt);
        display.drawTextLeftAlign(0, y, "Can't access GPS");
      } else {
        display.setColor(UIColor::primary_txt);
        uint32_t fix_age = nmea->getLastFixAge();   // the position below is the last saved fix
        if (nmea->isValid()) strcpy(buf, "fix");
        else if (fix_age == UINT32_MAX) strcpy(buf, "no fix");
        else if (fix_age < 60) snprintf(buf, sizeof(buf), "fix %lus", (unsigned long)fix_age);
        else if (fix_age < 3600) snprintf(buf, sizeof(buf), "fix %lum", (unsigned long)(fix_age / 60));
        else snprintf(buf, sizeof(buf), "fix %luh", (unsigned long)(fix_age / 3600));
        display.drawTextRightAlign(display.width()-1, y, buf);
        y = y + 12;
        display.setColor(UIColor::secondary_txt);
        display.drawTextLeftAlign(0, y, "sat");
        display.setColor(UIColor::primary_txt);
        sprintf(buf, "%d", nmea->satellitesCount());
        display.drawTextRightAlign(display.width()-1, y, buf);
        y = y + 12;
        display.setColor(UIColor::secondary_txt);
        display.drawTextLeftAlign(0, y, "pos");
        display.setColor(UIColor::primary_txt);
        sprintf(buf, "%.4f %.4f",
          nmea->getLatitude()/1000000., nmea->getLongitude()/1000000.);
        display.drawTextRightAlign(display.width()-1, y, buf);
        y = y + 12;
        display.setColor(UIColor::secondary_txt);
        display.drawTextLeftAlign(0, y, "alt");
        display.setColor(UIColor::primary_txt);
        sprintf(buf, "%.2f", nmea->getAltitude()/1000.);
        display.drawTextRightAlign(display.width()-1, y, buf);
        y = y + 12;
      }
    } else if (_page == HomePage::NAV) {
      LocationProvider* nmea = sensors.getLocationProvider();
      if (nmea == NULL || !nmea->isValid()) {
        // No fix state
        display.setColor(UIColor::title_txt);
        display.setTextSize(1);
        display.drawTextCentered(display.width() / 2, TOP_BAR_H + 12, "Waiting for fix...");
        char satbuf[16];
        if (nmea != NULL) {
          snprintf(satbuf, sizeof(satbuf), "Sats: %ld", nmea->satellitesCount());
        } else {
          strcpy(satbuf, "No GPS");
        }
        display.setColor(UIColor::secondary_txt);
        display.drawTextCentered(display.width() / 2, TOP_BAR_H + 28, satbuf);
      } else {
        // Speed in mph (getSpeed returns knots * 1000)
        float speed_mph = nmea->getSpeed() / 1000.0f * 1.15078f;
        // Track max speed
        if (speed_mph > _max_speed) _max_speed = speed_mph;
        // Odometer: accumulate distance using GPS position deltas (haversine)
        unsigned long now_ms = millis();
        if (speed_mph > 1.0f && (_odo_last == 0 || (now_ms - _odo_last) >= 2000)) {
          long cur_lat = nmea->getLatitude();   // microdegrees
          long cur_lon = nmea->getLongitude();
          if (_odo_last_lat != 0 || _odo_last_lon != 0) {
            // Haversine distance in miles
            float lat1 = _odo_last_lat / 1000000.0f * 3.14159f / 180.0f;
            float lat2 = cur_lat / 1000000.0f * 3.14159f / 180.0f;
            float dlat = lat2 - lat1;
            float dlon = (cur_lon - _odo_last_lon) / 1000000.0f * 3.14159f / 180.0f;
            float a = sinf(dlat / 2) * sinf(dlat / 2) +
                      cosf(lat1) * cosf(lat2) * sinf(dlon / 2) * sinf(dlon / 2);
            float c = 2.0f * atan2f(sqrtf(a), sqrtf(1.0f - a));
            float dist_mi = 3958.8f * c;  // Earth radius in miles
            if (dist_mi < 0.5f) {  // sanity cap: skip GPS jumps
              _odometer += dist_mi;
            }
          }
          _odo_last_lat = cur_lat;
          _odo_last_lon = cur_lon;
          _odo_last = now_ms;
        }
        // Course in degrees (getCourse returns thousandths of degrees)
        float course_deg = nmea->getCourse() / 1000.0f;
        bool moving = speed_mph > 2.0f;

        // 16-point compass lookup
        static const char* compass_dirs[] = {
          "N","NNE","NE","ENE","E","ESE","SE","SSE",
          "S","SSW","SW","WSW","W","WNW","NW","NNW"
        };

        // === Top row: speed, heading, sats ===
        display.setColor(UIColor::title_txt);
        display.setTextSize(1);
        char spdbuf[16];
        snprintf(spdbuf, sizeof(spdbuf), "%.0f/%.0f", speed_mph, _max_speed);
        display.setCursor(0, TOP_BAR_H);
        display.print(spdbuf);

        // Heading text (center-ish) or waypoint name
        if (_nav_has_waypoint) {
          char wpbuf[16];
          snprintf(wpbuf, sizeof(wpbuf), "->%s", _nav_wp_name);
          display.setColor(UIColor::primary_txt);
          display.drawTextCentered(display.width() / 2, TOP_BAR_H, wpbuf);
        } else if (moving) {
          int dir_idx = ((int)(course_deg + 11.25f) % 360) / 22.5f;
          if (dir_idx < 0) dir_idx = 0;
          if (dir_idx > 15) dir_idx = 15;
          display.setColor(UIColor::primary_txt);
          display.drawTextCentered(display.width() / 2, TOP_BAR_H, compass_dirs[dir_idx]);
        } else {
          display.setColor(UIColor::secondary_txt);
          display.drawTextCentered(display.width() / 2, TOP_BAR_H, "--");
        }

        // Satellite count (right, below name row)
        char satbuf[8];
        snprintf(satbuf, sizeof(satbuf), "%ldsat", nmea->satellitesCount());
        display.setColor(UIColor::secondary_txt);
        int satW = display.getTextWidth(satbuf);
        display.setCursor(display.width() - satW - 1, TOP_BAR_H + 10);
        display.print(satbuf);

        // === Center: Compass rose ===
        int cx = display.width() / 2;
        int cy = TOP_BAR_H + 30;
        int r = 12;

        // Draw compass circle using small dots
        display.setColor(UIColor::secondary_txt);
        for (int a = 0; a < 360; a += 15) {
          float rad = a * 3.14159f / 180.0f;
          int px = cx + (int)(r * sinf(rad));
          int py = cy - (int)(r * cosf(rad));
          display.fillRect(px, py, 1, 1);
        }

        // Cardinal direction labels
        display.setCursor(cx - 2, cy - r - 8);
        display.print("N");
        display.setCursor(cx - 2, cy + r + 2);
        display.print("S");
        display.setCursor(cx + r + 2, cy - 3);
        display.print("E");
        display.setCursor(cx - r - 8, cy - 3);
        display.print("W");

        // Direction arrow (only when moving)
        if (moving) {
          display.setColor(UIColor::title_txt);
          float rad = course_deg * 3.14159f / 180.0f;
          float sr = sinf(rad);
          float cr = cosf(rad);
          // Arrow tip
          int tipX = cx + (int)((r - 2) * sr);
          int tipY = cy - (int)((r - 2) * cr);
          // Arrow base (opposite direction, shorter)
          int baseX = cx - (int)(4 * sr);
          int baseY = cy + (int)(4 * cr);
          // Draw arrow line using small rects
          int steps = r;
          for (int s = 0; s <= steps; s++) {
            int px = baseX + (tipX - baseX) * s / steps;
            int py = baseY + (tipY - baseY) * s / steps;
            display.fillRect(px, py, 2, 2);
          }
          // Arrow head - wider near tip
          int lx = tipX - (int)(3 * cr);
          int ly = tipY - (int)(3 * sr);
          int rx = tipX + (int)(3 * cr);
          int ry = tipY + (int)(3 * sr);
          int mx = tipX + (int)(3 * sr);
          int my = tipY - (int)(3 * cr);
          // Draw arrowhead lines
          for (int s = 0; s <= 4; s++) {
            int px1 = lx + (mx - lx) * s / 4;
            int py1 = ly + (my - ly) * s / 4;
            display.fillRect(px1, py1, 1, 1);
            int px2 = rx + (mx - rx) * s / 4;
            int py2 = ry + (my - ry) * s / 4;
            display.fillRect(px2, py2, 1, 1);
          }
        }

        // === Waypoint target arrow (GREEN) ===
        float wp_bearing_rad = 0;
        float wp_dist_mi = 0;
        if (_nav_has_waypoint) {
          float my_lat = nmea->getLatitude() / 1000000.0f;
          float my_lon = nmea->getLongitude() / 1000000.0f;
          float lat1 = my_lat * 3.14159f / 180.0f;
          float lat2 = _nav_wp_lat * 3.14159f / 180.0f;
          float dLat = lat2 - lat1;
          float dLon = (_nav_wp_lon - my_lon) * 3.14159f / 180.0f;
          // Bearing (great circle)
          wp_bearing_rad = atan2f(sinf(dLon) * cosf(lat2),
                                  cosf(lat1) * sinf(lat2) - sinf(lat1) * cosf(lat2) * cosf(dLon));
          // Distance (Haversine, R = 3958.8 mi)
          float a = sinf(dLat / 2) * sinf(dLat / 2) +
                    cosf(lat1) * cosf(lat2) * sinf(dLon / 2) * sinf(dLon / 2);
          wp_dist_mi = 2 * 3958.8f * atan2f(sqrtf(a), sqrtf(1 - a));

          // Draw target arrow on compass (GREEN line from center toward bearing)
          display.setColor(UIColor::primary_txt);
          float bsr = sinf(wp_bearing_rad);
          float bcr = cosf(wp_bearing_rad);
          int btipX = cx + (int)((r - 1) * bsr);
          int btipY = cy - (int)((r - 1) * bcr);
          int bbaseX = cx + (int)(2 * bsr);
          int bbaseY = cy - (int)(2 * bcr);
          for (int s = 0; s <= r; s++) {
            int px = bbaseX + (btipX - bbaseX) * s / r;
            int py = bbaseY + (btipY - bbaseY) * s / r;
            display.fillRect(px, py, 2, 2);
          }
          // Small arrowhead
          int blx = btipX - (int)(2 * bcr);
          int bly = btipY - (int)(2 * bsr);
          int brx = btipX + (int)(2 * bcr);
          int bry = btipY + (int)(2 * bsr);
          int bmx = btipX + (int)(2 * bsr);
          int bmy = btipY - (int)(2 * bcr);
          for (int s = 0; s <= 3; s++) {
            int px1 = blx + (bmx - blx) * s / 3;
            int py1 = bly + (bmy - bly) * s / 3;
            display.fillRect(px1, py1, 1, 1);
            int px2 = brx + (bmx - brx) * s / 3;
            int py2 = bry + (bmy - bry) * s / 3;
            display.fillRect(px2, py2, 1, 1);
          }
        }

        // === Bottom rows ===
        if (_nav_has_waypoint) {
          // Distance (left)
          display.setColor(UIColor::primary_txt);
          char distbuf[12];
          if (wp_dist_mi < 0.1f) {
            snprintf(distbuf, sizeof(distbuf), "%.0fft", wp_dist_mi * 5280);
          } else if (wp_dist_mi < 10.0f) {
            snprintf(distbuf, sizeof(distbuf), "%.2fmi", wp_dist_mi);
          } else {
            snprintf(distbuf, sizeof(distbuf), "%.1fmi", wp_dist_mi);
          }
          display.setCursor(0, 56);
          display.print(distbuf);

          // ETE from VMG (right)
          char etebuf[10];
          float heading_rad = course_deg * 3.14159f / 180.0f;
          float vmg = speed_mph * cosf(heading_rad - wp_bearing_rad);
          if (vmg > 0.5f) {
            float ete_min = (wp_dist_mi / vmg) * 60.0f;
            if (ete_min < 60) {
              snprintf(etebuf, sizeof(etebuf), "%.0fm", ete_min);
            } else {
              int hrs = (int)(ete_min / 60);
              int mins = (int)ete_min % 60;
              snprintf(etebuf, sizeof(etebuf), "%dh%02dm", hrs, mins);
            }
          } else {
            strcpy(etebuf, "--");
          }
          int eteW = display.getTextWidth(etebuf);
          display.setCursor(display.width() - eteW - 1, 56);
          display.print(etebuf);
        } else {
          // Default: alt + odometer
          display.setColor(UIColor::secondary_txt);
          float alt_ft = nmea->getAltitude() / 1000.0f * 3.28084f;
          char altbuf[12];
          snprintf(altbuf, sizeof(altbuf), "%.0fft", alt_ft);
          display.setCursor(0, 56);
          display.print(altbuf);

          // Odometer (right side of same row)
          char odobuf[14];
          if (_odometer < 10.0f) {
            snprintf(odobuf, sizeof(odobuf), "%.2fmi", _odometer);
          } else {
            snprintf(odobuf, sizeof(odobuf), "%.1fmi", _odometer);
          }
          int odoW = display.getTextWidth(odobuf);
          display.setCursor(display.width() - odoW - 1, 56);
          display.print(odobuf);
        }
      }
      // Keep screen on while nav screen lock is active
      if (_nav_screen_lock) {
        _task->extendAutoOff();
      }
      return 1000; // refresh every 1s for live GPS data
#endif
#if UI_SENSORS_PAGE == 1
    } else if (_page == HomePage::SENSORS) {
      int y = TOP_BAR_H;
      refresh_sensors();
      char buf[30];
      char name[30];
      LPPReader r(sensors_lpp.getBuffer(), sensors_lpp.getSize());

      for (int i = 0; i < sensors_scroll_offset; i++) {
        uint8_t channel, type;
        r.readHeader(channel, type);
        r.skipData(type);
      }

      for (int i = 0; i < (sensors_scroll?UI_RECENT_LIST_SIZE:sensors_nb); i++) {
        uint8_t channel, type;
        if (!r.readHeader(channel, type)) { // reached end, reset
          r.reset();
          r.readHeader(channel, type);
        }

        display.setCursor(0, y);
        float v;
        switch (type) {
          case LPP_GPS: // GPS
            float lat, lon, alt;
            r.readGPS(lat, lon, alt);
            strcpy(name, "gps"); sprintf(buf, "%.4f %.4f", lat, lon);
            break;
          case LPP_VOLTAGE:
            r.readVoltage(v);
            strcpy(name, "voltage"); sprintf(buf, "%6.2f", v);
            break;
          case LPP_CURRENT:
            r.readCurrent(v);
            strcpy(name, "current"); sprintf(buf, "%.3f", v);
            break;
          case LPP_TEMPERATURE:
            r.readTemperature(v);
            strcpy(name, "temperature"); sprintf(buf, "%.2f", v);
            break;
          case LPP_RELATIVE_HUMIDITY:
            r.readRelativeHumidity(v);
            strcpy(name, "humidity"); sprintf(buf, "%.2f", v);
            break;
          case LPP_BAROMETRIC_PRESSURE:
            r.readPressure(v);
            strcpy(name, "pressure"); sprintf(buf, "%.2f", v);
            break;
          case LPP_ALTITUDE:
            r.readAltitude(v);
            strcpy(name, "altitude"); sprintf(buf, "%.0f", v);
            break;
          case LPP_POWER:
            r.readPower(v);
            strcpy(name, "power"); sprintf(buf, "%6.2f", v);
            break;
          default:
            r.skipData(type);
            strcpy(name, "unk"); sprintf(buf, "");
        }
        display.setCursor(0, y);
        display.setColor(UIColor::secondary_txt);
        display.print(name);
        display.setColor(UIColor::primary_txt);
        display.setCursor(
          display.width()-display.getTextWidth(buf)-1, y
        );
        display.print(buf);
        y = y + 12;
      }
      if (sensors_scroll) sensors_scroll_offset = (sensors_scroll_offset+1)%sensors_nb;
      else sensors_scroll_offset = 0;
#endif
    } else if (_page == HomePage::SETTINGS) {
      display.setTextSize(1);
      display.setColor(UIColor::title_txt);
      display.drawTextCentered(display.width() / 2, TOP_BAR_H, "-- Settings --");

      uint8_t items[32];
      int n = buildSettings(items);
      clampSettingsSel(items, n);

      const int visible = 4;
      // Also show the headers / read-only rows that follow the selection, as they can't be selected
      int last = _settings_sel;
      while (last + 1 < n && !settingSelectable(items[last + 1])) last++;
      int scroll = last - visible + 1;
      if (scroll > _settings_sel) scroll = _settings_sel;
      if (scroll < 0) scroll = 0;

      int y = TOP_BAR_H + 10;
      for (int i = scroll; i < scroll + visible && i < n; i++, y += 10) {
        uint8_t id = items[i];
        if (settingIsHeader(id)) {
          const char* h = settingHeaderText(id);
          display.setColor(UIColor::secondary_txt);
          display.setCursor(2, y);
          display.print(h);
          display.fillRect(2, y + 8, (int)strlen(h) * 6, 1);  // underline section header
          continue;
        }
        bool selected = (i == _settings_sel) && !_sb_active;
        display.setColor(selected ? UIColor::title_txt : UIColor::secondary_txt);
        if (selected) { display.setCursor(0, y); display.print(">"); }
        formatSettingRow(id, tmp, sizeof(tmp));
        display.drawTextEllipsized(8, y, display.width() - 8, tmp);
      }
      if (_radio_edit_mode) _needs_fast_refresh = true;  // animate TX-power blink
    } else if (_page == HomePage::SHUTDOWN) {
      display.setColor(UIColor::corp_blue);
      display.setTextSize(1);
      if (_shutdown_init) {
        display.drawTextCentered(display.width() / 2, TOP_BAR_H + 14, "hibernating...");
      } else {
        display.drawXbm((display.width() - 32) / 2, TOP_BAR_H + 4, power_icon, 32, 32);
        display.drawTextCentered(display.width() / 2, TOP_BAR_H + 40, "hibernate:" PRESS_LABEL);
      }
    }
    // Faster refresh when scrolling message text
    if (_page == HomePage::MESSAGES && _msg_scroll_px > 0) {
      return 400;
    }
    // Fast refresh for flashing ping indicator on Signals page
    if (_page == HomePage::SIGNALS && _task->_auto_ping_pending) return 300;
    if (_needs_fast_refresh) return 1000;  // update live timers every second
    return 5000;   // next render after 5000 ms
  }

  bool handleInput(char c) override {
    if (_launcher_active) return handleLauncherKey(c);
    if (_sb_active) return handleStatusBarKey(c);

    if (!_page_active) {
      // === LEVEL 1: CAROUSEL NAVIGATION ===
      if (c == KEY_LEFT || c == KEY_PREV) {
        _page = (_page + HomePage::Count - 1) % HomePage::Count;
        return true;
      }
      if (c == KEY_NEXT || c == KEY_RIGHT) {
        _page = (_page + 1) % HomePage::Count;
        return true;
      }
      if (c == KEY_UP) {
        enterStatusBar();
        return true;
      }
      if (c == KEY_DOWN) {
        // Open the quick-jump launcher (works from any carousel page)
        _launcher_active = true;
        _launcher_sel = _page;
        return true;
      }
      if (c == KEY_ENTER) {
        if (_page == HomePage::FIRST) {  // Home center button → quick-jump launcher
          _launcher_active = true;
          _launcher_sel = _page;
          return true;
        }
        _page_active = true;
        // Reset page state on entry from carousel
        if (_page == HomePage::MESSAGES) {
          _msg_sel = 0xFF;  // clamp to newest on render
          _msg_sel_prev = 0xFF;
          _msg_scroll_px = 0;
          _msg_vscroll = 0;
          _msg_compose_menu = false;
          _msg_target_menu = false;
          _msg_detail = false;
        }
        return true;
      }
      return false;
    }

    // === LEVEL 2: INSIDE PAGE ===

    // Return from status-bar-launched page: restore previous location
    if (_sb_return && c == KEY_CANCEL && !isInSubState()) {
      _page = _sb_prev_page;
      _page_active = _sb_prev_active;
      _sb_return = false;
      return true;
    }

#if MESHWX_WEATHER
    if (_page == HomePage::WEATHER) return handleWeatherKey(c);
#endif

    if (_page == HomePage::TRACE) {
      if (_ct_gps_pending || _ct_gps_done || _ct_gps_no_fix) {
        if (c == KEY_CANCEL) {
          _ct_gps_pending = false;
          _ct_gps_done = false;
          _ct_gps_no_fix = false;
          _ct_detail_scroll = 0;
          reselectContact(_ct_target_name);
          _ct_action = true;
          return true;
        }
        if (c == KEY_ENTER && _ct_gps_done) {
          // Navigate to this contact's location
          ContactCache* cc = findCache(_ct_path_key);
          if (cc && cc->has_gps) {
            _nav_wp_lat = cc->gps_lat;
            _nav_wp_lon = cc->gps_lon;
            strncpy(_nav_wp_name, _ct_target_name, sizeof(_nav_wp_name) - 1);
            _nav_wp_name[sizeof(_nav_wp_name) - 1] = '\0';
            _nav_has_waypoint = true;
            _ct_gps_pending = false;
            _ct_gps_done = false;
            _ct_gps_no_fix = false;
            _page = HomePage::NAV;
          }
          return true;
        }
        if (_ct_gps_done) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_ping_pending || _ct_ping_done) {
        if (c == KEY_CANCEL || c == KEY_ENTER) {
          _ct_ping_pending = false;
          _ct_ping_done = false;
          _ct_detail_scroll = 0;
          reselectContact(_ct_target_name);
          _ct_action = true;  // return to contact card
          return true;
        }
        if (_ct_ping_done) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_status_pending || _ct_status_done) {
        if (c == KEY_CANCEL || c == KEY_ENTER) {
          _ct_status_pending = false;
          _ct_status_done = false;
          _ct_detail_scroll = 0;
          reselectContact(_ct_target_name);
          _ct_action = true;  // return to contact card
          return true;
        }
        if (_ct_status_done) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_telem_pending || _ct_telem_done) {
        if (c == KEY_CANCEL || c == KEY_ENTER) {
          _ct_telem_pending = false;
          _ct_telem_done = false;
          _ct_detail_scroll = 0;
          reselectContact(_ct_target_name);
          _ct_action = true;  // return to contact card
          return true;
        }
        if (_ct_telem_done) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_path_pending) {
        if (c == KEY_CANCEL || c == KEY_ENTER) {
          _ct_path_pending = false;
          _ct_path_found = false;
          _ct_detail_scroll = 0;
          reselectContact(_ct_target_name);
          _ct_action = true;  // return to contact card
          return true;
        }
        if (_ct_path_found) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_action) {
        // Action/detail menu
        if (c == KEY_CANCEL) {
          _ct_action = false;
          _ct_detail_scroll = 0;
          return true;
        }
        if (c == KEY_UP) {
          if (_ct_action_sel > 0) {
            _ct_action_sel--;
            if (_ct_action_sel < _ct_detail_scroll) _ct_detail_scroll = _ct_action_sel;
          } else if (_ct_detail_scroll > 0) {
            _ct_detail_scroll--;
          }
          return true;
        }
        if (c == KEY_DOWN) {
          if (_ct_action_sel < _ct_action_count - 1) {
            _ct_action_sel++;
            if (_ct_action_sel >= _ct_detail_scroll + 4) _ct_detail_scroll = _ct_action_sel - 3;
          } else {
            // Scroll down into info lines
            ContactInfo ci;
            if (getContactByKey(_ct_action_key, ci)) {
              ContactCache* cc = findCache(ci.id.pub_key);
              int total = _ct_action_count + 1; // +1 for "last heard"
              if (cc && cc->has_path_info) total += 2;
              if (cc && cc->has_telem) total += 1;
              if (cc && cc->has_status) total += 2;
              if (_ct_detail_scroll + 4 < total) _ct_detail_scroll++;
            }
          }
          return true;
        }
        if (c == KEY_ENTER) {
          ContactInfo ci;
          if (getContactByKey(_ct_action_key, ci)) {
            // Determine which action was selected
            const char* actions[8];
            uint8_t act_count = 0;
            if (ci.type == ADV_TYPE_CHAT) {
              actions[act_count++] = "Send DM";
              actions[act_count++] = "Find Path";
              actions[act_count++] = "Telemetry";
#if ENV_INCLUDE_GPS == 1
              actions[act_count++] = "Send GPS";
              actions[act_count++] = "Req Location";
#endif
            } else if (ci.type == ADV_TYPE_REPEATER) {
              actions[act_count++] = "Ping";
              actions[act_count++] = "Find Path";
              actions[act_count++] = "Telemetry";
              actions[act_count++] = "Status";
            } else {
              actions[act_count++] = "Find Path";
              actions[act_count++] = "Telemetry";
            }
#if ENV_INCLUDE_GPS == 1
            {
              ContactCache* ncc = findCache(ci.id.pub_key);
              bool has_advert_gps = (ci.gps_lat != 0 || ci.gps_lon != 0);
              bool has_cached_gps = (ncc && ncc->has_gps);
              if (has_advert_gps || has_cached_gps) {
                actions[act_count++] = "Navigate";
              }
            }
#endif
            const char* chosen = actions[_ct_action_sel];
            if (strcmp(chosen, "Ping") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendPing(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _ct_action = false;
                _ct_ping_pending = true;
                _ct_ping_done = false;
                _ct_detail_scroll = 0;
                _ct_ping_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
            } else if (strcmp(chosen, "Send DM") == 0) {
              _ct_action = false;
              _task->startDMCompose(ci);
            } else if (strcmp(chosen, "Find Path") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendPathFind(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _ct_action = false;
                _ct_path_pending = true;
                _ct_path_found = false;
                _ct_detail_scroll = 0;
                _ct_path_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
            } else if (strcmp(chosen, "Telemetry") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendTelemetryReq(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _ct_action = false;
                _ct_telem_pending = true;
                _ct_telem_done = false;
                _ct_detail_scroll = 0;
                _ct_telem_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
            } else if (strcmp(chosen, "Status") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendStatusReq(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _ct_action = false;
                _ct_status_pending = true;
                _ct_status_done = false;
                _ct_detail_scroll = 0;
                _ct_status_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
#if ENV_INCLUDE_GPS == 1
            } else if (strcmp(chosen, "Send GPS") == 0) {
              _ct_action = false;
              _task->sendGPSDM(ci);
            } else if (strcmp(chosen, "Req Location") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendTelemetryReq(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _ct_action = false;
                _ct_gps_pending = true;
                _ct_gps_done = false;
                _ct_gps_no_fix = false;
                _ct_detail_scroll = 0;
                _ct_gps_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
            } else if (strcmp(chosen, "Navigate") == 0) {
              // Copy GPS coords to waypoint state
              ContactCache* ncc = findCache(ci.id.pub_key);
              bool has_cached_gps = (ncc && ncc->has_gps);
              if (has_cached_gps) {
                _nav_wp_lat = ncc->gps_lat;
                _nav_wp_lon = ncc->gps_lon;
              } else {
                // From advert (microdegrees to decimal degrees)
                _nav_wp_lat = ci.gps_lat / 1000000.0f;
                _nav_wp_lon = ci.gps_lon / 1000000.0f;
              }
              strncpy(_nav_wp_name, ci.name, sizeof(_nav_wp_name) - 1);
              _nav_wp_name[sizeof(_nav_wp_name) - 1] = '\0';
              _nav_has_waypoint = true;
              _ct_action = false;
              _page = HomePage::NAV;
#endif
            }
          }
          return true;
        }
        return true;
      }
      // Back out of contact list
      if (c == KEY_CANCEL) {
        _page_active = false;
        return true;
      }
      // Contact filter: LEFT/RIGHT cycles filter
      if (c == KEY_LEFT) {
        _ct_filter = (_ct_filter + 2) % 3;
        _ct_sel = 0;
        rebuildContactsSorted();
        return true;
      }
      if (c == KEY_RIGHT) {
        _ct_filter = (_ct_filter + 1) % 3;
        _ct_sel = 0;
        rebuildContactsSorted();
        return true;
      }
      // Contact list
      if (_ct_count > 0) {
        if (c == KEY_UP) {
          if (_ct_sel > 0) _ct_sel--;
          else enterStatusBar();
          return true;
        }
        if (c == KEY_DOWN) {
          if (_ct_sel < _ct_count - 1) _ct_sel++;
          else enterStatusBar();
          return true;
        }
        if (c == KEY_ENTER) {
          ContactInfo ci;
          if (the_mesh.getSavedContact(_ct_sorted[_ct_sel], ci)) {
            memcpy(_ct_action_key, ci.id.pub_key, PUB_KEY_SIZE);
            _ct_action = true;
            _ct_action_sel = 0;
            _ct_detail_scroll = 0;
          }
          return true;
        }
      }
      if ((c == KEY_UP || c == KEY_DOWN) && _ct_count == 0) {
        enterStatusBar();
        return true;
      }
      return false;
    }
    if (_page == HomePage::NEARBY) {
      if (_scan_action) {
        if (c == KEY_CANCEL) {
          _scan_action = false;
          _scan_detail_scroll = 0;
          return true;
        }
        if (c == KEY_UP) {
          if (_scan_action_sel > 0) {
            _scan_action_sel--;
            if (_scan_action_sel < _scan_detail_scroll) _scan_detail_scroll = _scan_action_sel;
          } else if (_scan_detail_scroll > 0) {
            _scan_detail_scroll--;
          }
          return true;
        }
        if (c == KEY_DOWN) {
          if (_scan_action_sel < _scan_action_count - 1) {
            _scan_action_sel++;
            if (_scan_action_sel >= _scan_detail_scroll + 4) _scan_detail_scroll = _scan_action_sel - 3;
          } else {
            // Scroll into info lines
            ScanResult& sr = _scan_results[_scan_sel];
            int total = _scan_action_count + 4; // 4 info lines always present
            if (sr.in_contacts) {
              ContactCache* cc = findCache(sr.pub_key);
              if (cc && cc->has_path_info) total += 1;
              if (cc && cc->has_telem) total += 1;
              if (cc && cc->has_status) total += 1;
            }
            if (_scan_detail_scroll + 4 < total) _scan_detail_scroll++;
          }
          return true;
        }
        if (c == KEY_ENTER && _scan_action_count > 0) {
          ScanResult& sr = _scan_results[_scan_sel];
          ContactInfo ci;
          if (sr.in_contacts && getContactByKey(sr.pub_key, ci)) {
            const char* actions[6];
            uint8_t act_count = 0;
            if (sr.node_type == ADV_TYPE_REPEATER) {
              actions[act_count++] = "Ping";
            }
            actions[act_count++] = "Find Path";
            actions[act_count++] = "Telemetry";
            if (sr.node_type == ADV_TYPE_REPEATER) {
              actions[act_count++] = "Status";
            }
#if ENV_INCLUDE_GPS == 1
            {
              ContactCache* ncc = findCache(ci.id.pub_key);
              bool has_gps = (ci.gps_lat != 0 || ci.gps_lon != 0) || (ncc && ncc->has_gps);
              if (has_gps) {
                actions[act_count++] = "Navigate";
              }
            }
#endif
            const char* chosen = actions[_scan_action_sel];
            if (strcmp(chosen, "Ping") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendPing(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _scan_action = false;
                _ct_ping_pending = true;
                _ct_ping_done = false;
                _ct_detail_scroll = 0;
                _ct_ping_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
            } else if (strcmp(chosen, "Find Path") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendPathFind(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _scan_action = false;
                _ct_path_pending = true;
                _ct_path_found = false;
                _ct_detail_scroll = 0;
                _ct_path_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
            } else if (strcmp(chosen, "Telemetry") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendTelemetryReq(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _scan_action = false;
                _ct_telem_pending = true;
                _ct_telem_done = false;
                _ct_detail_scroll = 0;
                _ct_telem_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
            } else if (strcmp(chosen, "Status") == 0) {
              uint32_t est_timeout;
              int result = the_mesh.sendStatusReq(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _scan_action = false;
                _ct_status_pending = true;
                _ct_status_done = false;
                _ct_detail_scroll = 0;
                _ct_status_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
#if ENV_INCLUDE_GPS == 1
            } else if (strcmp(chosen, "Navigate") == 0) {
              ContactCache* ncc = findCache(ci.id.pub_key);
              bool has_cached_gps = (ncc && ncc->has_gps);
              if (has_cached_gps) {
                _nav_wp_lat = ncc->gps_lat;
                _nav_wp_lon = ncc->gps_lon;
              } else {
                _nav_wp_lat = ci.gps_lat / 1000000.0f;
                _nav_wp_lon = ci.gps_lon / 1000000.0f;
              }
              strncpy(_nav_wp_name, ci.name, sizeof(_nav_wp_name) - 1);
              _nav_wp_name[sizeof(_nav_wp_name) - 1] = '\0';
              _nav_has_waypoint = true;
              _scan_action = false;
              _page = HomePage::NAV;
#endif
            }
          }
          return true;
        }
        return true;
      }
      // Handle pending sub-states (path/telem/status results)
      if (_ct_gps_pending || _ct_gps_done || _ct_gps_no_fix) {
        if (c == KEY_CANCEL) {
          _ct_gps_pending = false; _ct_gps_done = false; _ct_gps_no_fix = false;
          _ct_detail_scroll = 0;
          _scan_action = true;
          return true;
        }
#if ENV_INCLUDE_GPS == 1
        if (c == KEY_ENTER && _ct_gps_done) {
          ContactCache* cc = findCache(_ct_path_key);
          if (cc && cc->has_gps) {
            _nav_wp_lat = cc->gps_lat; _nav_wp_lon = cc->gps_lon;
            strncpy(_nav_wp_name, _ct_target_name, sizeof(_nav_wp_name) - 1);
            _nav_wp_name[sizeof(_nav_wp_name) - 1] = '\0';
            _nav_has_waypoint = true;
            _ct_gps_pending = false; _ct_gps_done = false; _ct_gps_no_fix = false;
            _page = HomePage::NAV;
          }
          return true;
        }
#endif
        if (_ct_gps_done) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_ping_pending || _ct_ping_done) {
        if (c == KEY_CANCEL || c == KEY_ENTER) {
          _ct_ping_pending = false; _ct_ping_done = false;
          _ct_detail_scroll = 0;
          _scan_action = true;
          return true;
        }
        if (_ct_ping_done) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_status_pending || _ct_status_done) {
        if (c == KEY_CANCEL || c == KEY_ENTER) {
          _ct_status_pending = false; _ct_status_done = false;
          _ct_detail_scroll = 0;
          _scan_action = true;
          return true;
        }
        if (_ct_status_done) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_telem_pending || _ct_telem_done) {
        if (c == KEY_CANCEL || c == KEY_ENTER) {
          _ct_telem_pending = false; _ct_telem_done = false;
          _ct_detail_scroll = 0;
          _scan_action = true;
          return true;
        }
        if (_ct_telem_done) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      if (_ct_path_pending) {
        if (c == KEY_CANCEL || c == KEY_ENTER) {
          _ct_path_pending = false; _ct_path_found = false;
          _ct_detail_scroll = 0;
          _scan_action = true;
          return true;
        }
        if (_ct_path_found) {
          if (c == KEY_UP && _ct_detail_scroll > 0) { _ct_detail_scroll--; return true; }
          if (c == KEY_DOWN && _ct_detail_scroll < 3) { _ct_detail_scroll++; return true; }
        }
        return true;
      }
      // Result list
      if (c == KEY_CANCEL) {
        _page_active = false;
        return true;
      }
      // RIGHT or ENTER (when empty): start/restart scan
      if (c == KEY_RIGHT || (c == KEY_ENTER && _scan_count == 0)) {
        _scan_tag = random(1, 0x7FFFFFFF);
        the_mesh.startDiscoveryScan(_scan_tag);
        _scan_active = true;
        _scan_timeout = millis() + 8000;
        _scan_count = 0;
        memset(_scan_results, 0, sizeof(_scan_results));
        _scan_sel = 0;
        return true;
      }
      // ENTER on a result: open action menu
      if (c == KEY_ENTER && _scan_count > 0) {
        ScanResult& sr = _scan_results[_scan_sel];
        if (sr.valid && sr.in_contacts) {
          _scan_action = true;
          _scan_action_sel = 0;
          _scan_detail_scroll = 0;
        } else {
          _task->showAlert("Not in contacts", 1000);
        }
        return true;
      }
      if (c == KEY_UP && _scan_count > 0) {
        if (_scan_sel > 0) _scan_sel--;
        else enterStatusBar();
        return true;
      }
      if (c == KEY_DOWN && _scan_count > 0) {
        if (_scan_sel < _scan_count - 1) _scan_sel++;
        else enterStatusBar();
        return true;
      }
      if ((c == KEY_UP || c == KEY_DOWN) && _scan_count == 0) {
        enterStatusBar();
        return true;
      }
      return false;
    }
    if (_page == HomePage::SIGNALS) {
      if (_sig_action) {
        if (c == KEY_CANCEL) {
          _sig_action = false;
          return true;
        }
        if (c == KEY_UP) {
          if (_sig_detail_scroll > 0) _sig_detail_scroll--;
          else if (_sig_action_sel > 0) _sig_action_sel--;
          return true;
        }
        if (c == KEY_DOWN) {
          if (_sig_action_sel < 2) _sig_action_sel++;
          else if (_sig_detail_scroll < 4) _sig_detail_scroll++;
          return true;
        }
        if (c == KEY_ENTER) {
          if (_sig_action_sel == 0) {
            // Ping
            if (_task->_auto_ping_queue_count == 0 && !_task->_auto_ping_pending && !_task->_probe_active) {
              DigitainoUI::SignalEntry& se = _task->_signals[_sig_sel];
              se.tx_failed = false;
              se.fail_count = 0;
              se.has_tx = false;
              _task->_auto_ping_queue[0] = se.id;
              _task->_manual_ping_id = se.id;
              _task->_auto_ping_queue_count = 1;
              _task->_auto_ping_next = 0;
              _task->_auto_ping_next_time = millis() + 500;
              _task->showAlert("Ping queued", 800);
            } else {
              _task->showAlert("Ping busy", 800);
            }
            _sig_action = false;
          } else if (_sig_action_sel == 1) {
            // Delete
            for (uint8_t i = _sig_sel; i + 1 < _task->_signal_count; i++) {
              _task->_signals[i] = _task->_signals[i + 1];
            }
            _task->_signal_count--;
            if (_task->_signal_cycle > 0) _task->_signal_cycle--;
            if (_sig_sel > 0 && _sig_sel >= _task->_signal_count) _sig_sel = _task->_signal_count - 1;
            _sig_action = false;
          } else if (_sig_action_sel == 2) {
            // Watch/Unwatch: alert when this repeater's TX fails or it goes silent
            DigitainoUI::SignalEntry& se = _task->_signals[_sig_sel];
            if (_task->isWatchedSignal(se)) {
              _task->setWatchedSignal(se, false);
              _task->showAlert("Watch off", 800);
            } else if (_task->setWatchedSignal(se, true)) {
              _task->showAlert("Watching", 800);
            } else {
              // needs a confirmed multi-byte identity first (ambiguous 1-byte id)
              _task->showAlert("Ping it first", 1000);
            }
            _sig_action = false;
          }
          return true;
        }
        return true;
      }
      // Signal list
      if (c == KEY_CANCEL) {
        _page_active = false;
        return true;
      }
      if (c == KEY_ENTER && _task->_signal_count > 0) {
        _sig_action = true;
        _sig_action_sel = 0;
        _sig_detail_scroll = 0;
        return true;
      }
      if (c == KEY_UP && _task->_signal_count > 0) {
        if (_sig_sel > 0) _sig_sel--;
        else enterStatusBar();
        return true;
      }
      if (c == KEY_DOWN && _task->_signal_count > 0) {
        if (_sig_sel < _task->_signal_count - 1) _sig_sel++;
        else enterStatusBar();
        return true;
      }
      if ((c == KEY_UP || c == KEY_DOWN) && _task->_signal_count == 0) {
        enterStatusBar();
        return true;
      }
      return false;
    }
    if (_page == HomePage::MESSAGES) {
      int total = countFilteredMsgs();
      if (_msg_detail) {
        // In detail view
        if (c == KEY_CANCEL) {
          if (_msg_reply_menu) {
            _msg_reply_menu = false;
          } else {
            _msg_detail = false;
            _msg_detail_scroll = 0;
            _path_sel = -1;
          }
          return true;
        }
        // LEFT/RIGHT: select repeaters on the path/heard-by line
        if (c == KEY_LEFT || c == KEY_RIGHT) {
          int _filt_idx = getFilteredMsgIndex(_msg_sel);
          if (_filt_idx < 0) return true;
          int buf_idx = (_task->_msg_log_next - 1 - _filt_idx + MSG_LOG_SIZE) % MSG_LOG_SIZE;
          auto& entry = _task->_msg_log[buf_idx];
          int plen = 0;
          if (!entry.is_sent && entry.path_len > 0 && entry.path_len != 0xFF) {
            plen = entry.path_len;
          } else if (entry.is_sent && entry.repeat_path_len > 0) {
            // Count only repeaters with signal data (matching display filter)
            for (int r = 0; r < entry.repeat_path_len; r++) {
              if (entry.repeat_path_rssi[r] != 0) plen++;
            }
          }
          if (plen > 0) {
            if (c == KEY_RIGHT) {
              if (_path_sel < 0) _path_sel = 0;
              else if (_path_sel < plen - 1) _path_sel++;
            } else { // KEY_LEFT
              if (_path_sel > 0) _path_sel--;
              else if (_path_sel == 0) _path_sel = -1;
            }
          }
          return true;
        }
        if (_msg_reply_menu) {
          if (c == KEY_UP || c == KEY_DOWN) {
            _msg_reply_sel = 1 - _msg_reply_sel;
            return true;
          }
        } else {
          if (c == KEY_UP) {
            if (_msg_detail_scroll > 0) _msg_detail_scroll--;
            return true;
          }
          if (c == KEY_DOWN) {
            _msg_detail_scroll++;  // clamped during render
            return true;
          }
        }
        if (c == KEY_ENTER && _path_sel >= 0 && total > 0) {
          // Ping selected repeater
          int _filt_idx2 = getFilteredMsgIndex(_msg_sel);
          if (_filt_idx2 < 0) return true;
          int buf_idx = (_task->_msg_log_next - 1 - _filt_idx2 + MSG_LOG_SIZE) % MSG_LOG_SIZE;
          auto& entry = _task->_msg_log[buf_idx];
          uint8_t rpt_hash = 0;
          const uint8_t* full_hash = NULL;
          uint8_t full_hash_size = 1;
          if (!entry.is_sent && entry.path_len > 0 && entry.path_len != 0xFF && _path_sel < entry.path_len) {
            uint8_t phs = entry.path_hash_size > 0 ? entry.path_hash_size : 1;
            full_hash = &entry.path[_path_sel * phs];
            full_hash_size = phs;
            rpt_hash = full_hash[0];
          } else if (entry.is_sent) {
            // Map display index to actual repeat_path index (filtered by signal)
            int mapped = 0, disp_idx = 0;
            for (int r = 0; r < entry.repeat_path_len; r++) {
              if (entry.repeat_path_rssi[r] != 0) {
                if (disp_idx == _path_sel) { mapped = r; break; }
                disp_idx++;
              }
            }
            if (mapped < entry.repeat_path_len) {
              uint8_t rphs = entry.repeat_path_hash_size > 0 ? entry.repeat_path_hash_size : 1;
              full_hash = &entry.repeat_path[mapped * rphs];
              full_hash_size = rphs;
              rpt_hash = full_hash[0];
            }
          }
          if (rpt_hash != 0) {
            // Resolve the hop to a UNIQUE contact (borrowing richer hash bytes from the
            // signal table if the stored hop is a short/ambiguous 1-byte prefix).
            ContactInfo ci;
            int m = resolveRepeaterContact(full_hash, full_hash_size, ci);
            if (m == 1) {
              uint32_t est_timeout;
              int result = the_mesh.sendPathFind(ci, est_timeout);
              if (result != MSG_SEND_FAILED) {
                _msg_detail = false;
                _msg_reply_menu = false;
                _path_sel = -1;
                _page = HomePage::TRACE;
                _page_active = true;
                memcpy(_ct_action_key, ci.id.pub_key, PUB_KEY_SIZE);  // card shown when the result closes
                _ct_action_sel = 0;
                _ct_path_pending = true;
                _ct_path_found = false;
                _ct_detail_scroll = 0;
                _ct_path_timeout = millis() + est_timeout + 2000;
                strncpy(_ct_target_name, ci.name, sizeof(_ct_target_name));
                _ct_target_name[sizeof(_ct_target_name) - 1] = '\0';
                memcpy(_ct_path_key, ci.id.pub_key, PUB_KEY_SIZE);
              } else {
                _task->showAlert("Send failed", 800);
              }
            } else {
              char alert[24];
              snprintf(alert, sizeof(alert), m == 0 ? "Unknown repeater %02X" : "Ambiguous ID %02X", rpt_hash);
              _task->showAlert(alert, 1000);
            }
          }
          return true;
        }
        if (c == KEY_ENTER && total > 0) {
          int _filt_idx3 = getFilteredMsgIndex(_msg_sel);
          if (_filt_idx3 < 0) return true;
          int buf_idx = (_task->_msg_log_next - 1 - _filt_idx3 + MSG_LOG_SIZE) % MSG_LOG_SIZE;
          auto& entry = _task->_msg_log[buf_idx];

          // Channel message reply: show reply type menu first
          if (entry.channel_idx >= 0 && !entry.is_sent) {
            if (!_msg_reply_menu) {
              // First press: show the reply type menu
              _msg_reply_menu = true;
              _msg_reply_sel = 0;
              _msg_detail_scroll = 255; // will be clamped during render to show bottom
              return true;
            }
            // Second press: execute selected reply
            _msg_detail = false;
            _msg_reply_menu = false;
            if (_msg_reply_sel == 0) {
              // Reply on channel with @sender
              ChannelDetails cd;
              if (the_mesh.getChannel(entry.channel_idx, cd)) {
                // Extract sender name from "sender: text" format for @mention
                const char* colon = strstr(entry.text, ": ");
                char mention[28] = "";
                if (colon && colon - entry.text < 24) {
                  int nlen = colon - entry.text;
                  mention[0] = '@';
                  memcpy(&mention[1], entry.text, nlen);
                  mention[1 + nlen] = ' ';
                  mention[2 + nlen] = '\0';
                }
                _task->startChannelCompose(entry.channel_idx, cd.name, mention[0] ? mention : NULL);
              }
            } else {
              // DM the sender directly
              const char* colon = strstr(entry.text, ": ");
              if (colon && colon - entry.text < 24) {
                char sender_name[24];
                int nlen = colon - entry.text;
                memcpy(sender_name, entry.text, nlen);
                sender_name[nlen] = '\0';
                ContactInfo ci;
                int n = the_mesh.getNumContacts();
                for (int i = 0; i < n; i++) {
                  if (the_mesh.getSavedContact(i, ci) && strcmp(ci.name, sender_name) == 0) {
                    _task->startDMCompose(ci);
                    return true;
                  }
                }
                _task->showAlert("Contact not found", 800);
              } else {
                _task->showAlert("Unknown sender", 800);
              }
            }
            return true;
          }
          // DM reply: compose DM to sender (no @mention needed)
          if (entry.contact_name[0] != '\0' && !entry.is_sent) {
            _msg_detail = false;
            ContactInfo ci;
            int n = the_mesh.getNumContacts();
            for (int i = 0; i < n; i++) {
              if (the_mesh.getSavedContact(i, ci) && strcmp(ci.name, entry.contact_name) == 0) {
                _task->startDMCompose(ci);
                return true;
              }
            }
            _task->showAlert("Contact not found", 800);
            return true;
          }
          // Resend: sent message with no heard repeats and not delivered
          if (entry.is_sent && entry.heard_repeats == 0 && !entry.delivered) {
            bool resent = false;
            // Strip any old TX marker BEFORE resending, so "(TX: #n)" never goes over the air
            {
              char* marker = strstr(entry.text, " (TX:");
              if (marker) *marker = '\0';
            }
            if (entry.channel_idx < 0 && entry.contact_name[0] != '\0') {
              // DM resend
              ContactInfo ci;
              int n = the_mesh.getNumContacts();
              for (int i = 0; i < n; i++) {
                if (the_mesh.getSavedContact(i, ci) && strcmp(ci.name, entry.contact_name) == 0) {
                  uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
                  uint32_t expected_ack = 0;
                  uint32_t est_timeout = 0;
                  the_mesh.sendMessageTracked(ci, ts, 0, entry.text, expected_ack, est_timeout);
                  the_mesh.registerExpectedAck(expected_ack, NULL);
                  entry.expected_ack = expected_ack;
                  entry.delivered = false;
                  resent = true;
                  break;
                }
              }
              if (!resent) {
                _task->showAlert("Contact not found", 800);
                return true;
              }
            } else if (entry.channel_idx >= 0) {
              // Channel resend
              ChannelDetails cd;
              if (the_mesh.getChannel(entry.channel_idx, cd)) {
                uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
                the_mesh.sendGroupMessage(ts, cd.channel,
                  the_mesh.getNodePrefs()->node_name, entry.text, strlen(entry.text));
                resent = true;
              } else {
                _task->showAlert("No channel", 800);
                return true;
              }
            }
            if (resent) {
              entry.tx_count++;
              int tlen = strlen(entry.text);
              snprintf(entry.text + tlen, sizeof(entry.text) - tlen, " (TX: #%d)", entry.tx_count);
              memcpy(entry.packet_hash, the_mesh.getLastSentHash(), MAX_HASH_SIZE);
              entry.heard_repeats = 0;
              _msg_detail = false;
              _task->showAlert("Resent!", 800);
            }
            return true;
          }
          return true;
        }
        return true; // consume all keys in detail mode
      }
      // Quick-send compose menu handling
      if (_msg_compose_menu) {
        // Count non-empty presets
        int preset_count = 0;
        int preset_indices[PRESET_MSG_COUNT];
        for (int i = 0; i < PRESET_MSG_COUNT; i++) {
          if (i == PRESET_GPS_INDEX) continue;
          if (preset_messages[i] && preset_messages[i][0] != '\0') {
            preset_indices[preset_count++] = i;
          }
        }
        int total_items = 1 + preset_count;
        if (c == KEY_UP) {
          if (_msg_compose_sel > 0) _msg_compose_sel--;
          else _msg_compose_menu = false;
          return true;
        }
        if (c == KEY_DOWN) {
          if (_msg_compose_sel < total_items - 1) _msg_compose_sel++;
          return true;
        }
        if (c == KEY_CANCEL) {
          _msg_compose_menu = false;
          return true;
        }
        if (c == KEY_ENTER) {
          if (_msg_compose_sel == 0) {
            // Keyboard: open full compose pre-targeted
            int fval = _msg_filter_channels[_msg_filter];
            if (fval >= 0) {
              ChannelDetails cd;
              if (the_mesh.getChannel(fval, cd)) {
                _msg_compose_menu = false;
                _task->startChannelCompose(fval, cd.name);
              } else {
                _task->showAlert("No channel", 800);
              }
            } else {
              // DM target
              int dm_idx = -fval - 2;
              const char* dm_name = (dm_idx >= 0 && dm_idx < 4) ? _msg_filter_dm_names[dm_idx] : NULL;
              if (dm_name) {
                ContactInfo ci;
                int n = the_mesh.getNumContacts();
                bool found = false;
                for (int i = 0; i < n; i++) {
                  if (the_mesh.getSavedContact(i, ci) && strcmp(ci.name, dm_name) == 0) {
                    _msg_compose_menu = false;
                    _task->startDMCompose(ci);
                    found = true;
                    break;
                  }
                }
                if (!found) _task->showAlert("Contact not found", 800);
              }
            }
            _msg_compose_menu = false;
            return true;
          } else {
            // Preset: send immediately
            int pi = preset_indices[_msg_compose_sel - 1];
            const char* text = preset_messages[pi];
            int fval = _msg_filter_channels[_msg_filter];
            if (fval >= 0) {
              // Channel send
              ChannelDetails cd;
              if (the_mesh.getChannel(fval, cd)) {
                uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
                bool ok = the_mesh.sendGroupMessage(ts, cd.channel,
                            the_mesh.getNodePrefs()->node_name, text, strlen(text));
                the_mesh.queueSentChannelMessage(fval, ts, text, strlen(text));
                _task->addToMsgLog("You", text, true, 0, fval, NULL, NULL, the_mesh.getLastSentHash());
                _task->notify(UIEventType::ack);
                _task->showAlert(ok ? "Sent!" : "Send failed", 800);
              } else {
                _task->showAlert("No channel", 800);
              }
            } else {
              // DM send
              int dm_idx = -fval - 2;
              const char* dm_name = (dm_idx >= 0 && dm_idx < 4) ? _msg_filter_dm_names[dm_idx] : NULL;
              if (dm_name) {
                ContactInfo ci;
                int n = the_mesh.getNumContacts();
                bool found = false;
                for (int i = 0; i < n; i++) {
                  if (the_mesh.getSavedContact(i, ci) && strcmp(ci.name, dm_name) == 0) {
                    uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
                    uint32_t expected_ack = 0;
                    uint32_t est_timeout = 0;
                    int result = the_mesh.sendMessageTracked(ci, ts, 0, text, expected_ack, est_timeout);
                    the_mesh.registerExpectedAck(expected_ack, NULL);
                    _task->addToMsgLog("You", text, true, 0, -1, ci.name, NULL, the_mesh.getLastSentHash(), expected_ack);
                    _task->notify(UIEventType::ack);
                    _task->showAlert(result > 0 ? "DM Sent!" : "DM failed", 800);
                    found = true;
                    break;
                  }
                }
                if (!found) _task->showAlert("Contact not found", 800);
              }
            }
            _msg_sel = 0xFF;  // scroll to latest after send
            _msg_compose_menu = false;
            return true;
          }
        }
        return true;  // consume all keys in compose menu
      }
      // Channel/DM target chooser (All tab)
      if (_msg_target_menu) {
        if (c == KEY_UP) {
          if (_msg_target_sel > 0) _msg_target_sel--;
          else _msg_target_menu = false;
          return true;
        }
        if (c == KEY_DOWN) {
          if (_msg_target_sel < 1) _msg_target_sel++;
          return true;
        }
        if (c == KEY_CANCEL) {
          _msg_target_menu = false;
          return true;
        }
        if (c == KEY_ENTER) {
          _msg_target_menu = false;
          _task->_preset_pending = false;  // composing, not sending a preset
          if (_msg_target_sel == 0) {
            _task->gotoChannelSelect();
          } else {
            _task->gotoContactSelect(false);
          }
          return true;
        }
        return true;
      }
      // CANCEL: back to carousel from message list
      if (c == KEY_CANCEL) {
        _page_active = false;
        _msg_filter = 0;  // reset filter on exit
        _msg_compose_menu = false;
        _msg_target_menu = false;
        return true;
      }
      // LEFT/RIGHT: cycle message filter
      if (c == KEY_LEFT) {
        rebuildMsgFilters();
        _msg_filter = (_msg_filter + _msg_filter_count - 1) % _msg_filter_count;
        _msg_sel = 0xFF;  // clamp to newest (bottom) on render
        _msg_sel_prev = 0xFF;
        _msg_scroll_px = 0;
        _msg_vscroll = 0;
        _msg_compose_menu = false;
        _msg_target_menu = false;
        return true;
      }
      if (c == KEY_RIGHT) {
        rebuildMsgFilters();
        _msg_filter = (_msg_filter + 1) % _msg_filter_count;
        _msg_sel = 0xFF;  // clamp to newest (bottom) on render
        _msg_sel_prev = 0xFF;
        _msg_scroll_px = 0;
        _msg_vscroll = 0;
        _msg_compose_menu = false;
        _msg_target_menu = false;
        return true;
      }
      {
        int filtered_total = countFilteredMsgs();
        if (filtered_total > 0) {
          if (_msg_sel >= filtered_total) _msg_sel = filtered_total - 1;
          if (c == KEY_UP) {
            if (_msg_sel > 0) _msg_sel--;
            else enterStatusBar();
            return true;
          }
          if (c == KEY_DOWN) {
            if (_msg_sel < filtered_total - 1) {
              _msg_sel++;
            } else if (_msg_filter > 0) {
              _msg_compose_menu = true;
              _msg_compose_sel = 0;
            } else {
              // "All" tab: show Channel/DM target chooser
              _msg_target_menu = true;
              _msg_target_sel = 0;
            }
            return true;
          }
          if (c == KEY_ENTER) {
            _msg_detail = true;
            _msg_detail_scroll = 0;
            _path_sel = -1;
            return true;
          }
        } else if (c == KEY_UP) {
          enterStatusBar();
          return true;
        } else if (c == KEY_DOWN) {
          // Allow compose from empty message list
          if (_msg_filter > 0) {
            _msg_compose_menu = true;
            _msg_compose_sel = 0;
          } else {
            _msg_target_menu = true;
            _msg_target_sel = 0;
          }
          return true;
        }
      }
      return false;
    }
    if (_page == HomePage::PRESETS) {
      if (_preset_target_choosing) {
        // Sub-menu: Channel / DM selection
        if (c == KEY_UP || c == KEY_DOWN) {
          _preset_target_sel = 1 - _preset_target_sel;
          return true;
        }
        if (c == KEY_CANCEL) {
          _preset_target_choosing = false;
          _task->_preset_pending = false;
          return true;
        }
        if (c == KEY_ENTER) {
          _preset_target_choosing = false;
          if (_preset_target_sel == 0) {
            // Channel: go to channel select, send preset after selection
            _task->gotoChannelSelect();
          } else {
            // DM: go to contact select, send preset after selection
            _task->gotoContactSelect(false);
          }
          return true;
        }
        return true;
      }
      if (_preset_edit_mode) {
        // Edit/Delete sub-menu key handling
        int preset_count = 0;
        for (int i = 0; i < PRESET_MSG_COUNT; i++) {
          if (preset_buf[i][0] != '\0') preset_count++;
        }
        if (c == KEY_CANCEL) {
          _preset_edit_mode = false;
          return true;
        }
        if (c == KEY_UP && _preset_edit_sel > 0) {
          _preset_edit_sel--;
          return true;
        }
        if (c == KEY_DOWN && _preset_edit_sel < preset_count - 1) {
          _preset_edit_sel++;
          return true;
        }
        if (c == KEY_ENTER && preset_count > 0) {
          // Delete selected preset: find the nth non-empty slot
          int nth = 0;
          for (int i = 0; i < PRESET_MSG_COUNT; i++) {
            if (preset_buf[i][0] == '\0') continue;
            if (nth == _preset_edit_sel) {
              // Shift remaining presets up
              for (int j = i; j < PRESET_MSG_COUNT - 1; j++) {
                strncpy(preset_buf[j], preset_buf[j + 1], PRESET_MAX_LEN);
              }
              preset_buf[PRESET_MSG_COUNT - 1][0] = '\0';
              preset_messages[PRESET_MSG_COUNT - 1] = preset_buf[PRESET_MSG_COUNT - 1];
              savePresetsToFile();
              _task->showAlert("Deleted!", 800);
              if (_preset_edit_sel >= preset_count - 1 && _preset_edit_sel > 0) _preset_edit_sel--;
              break;
            }
            nth++;
          }
          return true;
        }
        return true;
      }
      int total_items = PRESET_MSG_COUNT + 6;
      if (c == KEY_UP) {
        if (_preset_sel > 0) _preset_sel--;
        else enterStatusBar();
        return true;
      }
      if (c == KEY_DOWN) {
        if (_preset_sel < total_items - 1) _preset_sel++;
        else enterStatusBar();
        return true;
      }
      if (c == KEY_ENTER) {
        if (_preset_sel == PRESET_MSG_COUNT) {
          // "[Compose...]" selected
          _task->gotoComposeScreen();
          return true;
        }
        if (_preset_sel == PRESET_MSG_COUNT + 1) {
          // "[Reply DM...]" selected
          _task->_preset_pending = false;
          _task->gotoContactSelect(false);
          return true;
        }
        if (_preset_sel == PRESET_MSG_COUNT + 2) {
          // "[Send GPS DM...]" selected
          _task->_preset_pending = false;
          _task->gotoContactSelect(true);
          return true;
        }
        if (_preset_sel == PRESET_MSG_COUNT + 3) {
          // "[Channel Msg...]" selected
          _task->_preset_pending = false;
          _task->gotoChannelSelect();
          return true;
        }
        if (_preset_sel == PRESET_MSG_COUNT + 4) {
          // "[+ Add Message]" selected - enter compose, save result as preset
          if (findFreePresetSlot() < 0) {
            _task->showAlert("Presets full!", 800);
          } else {
            _task->_preset_add_mode = true;
            _task->gotoComposeScreen();
          }
          return true;
        }
        if (_preset_sel == PRESET_MSG_COUNT + 5) {
          // "[Edit/Delete]" selected
          _preset_edit_mode = true;
          _preset_edit_sel = 0;
          return true;
        }
        // Preset selected: resolve text, then show Channel/DM target sub-menu
        const char* text = NULL;
        char gps_text[48];
#if ENV_INCLUDE_GPS == 1
        if (_preset_sel == PRESET_GPS_INDEX) {
          LocationProvider* nmea = sensors.getLocationProvider();
          if (nmea != NULL && nmea->isValid()) {
            snprintf(gps_text, sizeof(gps_text), "GPS: %.6f, %.6f",
                     nmea->getLatitude() / 1000000.0, nmea->getLongitude() / 1000000.0);
            text = gps_text;
          } else {
            _task->showAlert("No GPS fix", 800);
            return true;
          }
        } else {
          text = preset_messages[_preset_sel];
        }
#else
        if (_preset_sel == PRESET_GPS_INDEX) {
          _task->showAlert("GPS not enabled", 800);
          return true;
        }
        text = preset_messages[_preset_sel];
#endif
        if (text != NULL && text[0] != '\0') {
          strncpy(_task->_pending_preset, text, sizeof(_task->_pending_preset) - 1);
          _task->_pending_preset[sizeof(_task->_pending_preset) - 1] = '\0';
          _task->_preset_pending = true;
          _preset_target_choosing = true;
          _preset_target_sel = 0;
        }
        return true;
      }
    }
    if (c == KEY_ENTER && _page == HomePage::ADVERT) {
      _task->notify(UIEventType::ack);
      mesh::Packet* pkt = (_node_prefs->advert_loc_policy == ADVERT_LOC_NONE)
          ? the_mesh.createSelfAdvert(_node_prefs->node_name)
          : the_mesh.createSelfAdvert(_node_prefs->node_name, sensors.node_lat, sensors.node_lon);
      if (pkt) {
        the_mesh.sendZeroHop(pkt);
        _task->showAlert("Advert sent!", 1000);
      } else {
        _task->showAlert("Advert failed..", 1000);
      }
      return true;
    }
#if ENV_INCLUDE_GPS == 1
    if (c == KEY_ENTER && _page == HomePage::GPS) {
      if (_node_prefs->ui_gps_action == 1) _task->triggerGPS(); else _task->toggleGPS();
      return true;
    }
    if (c == KEY_UP && _page == HomePage::NAV) {
      _nav_screen_lock = !_nav_screen_lock;
      _task->showAlert(_nav_screen_lock ? "Screen lock: ON" : "Screen lock: OFF", 800);
      return true;
    }
    if (c == KEY_DOWN && _page == HomePage::NAV) {
      if (_nav_has_waypoint) {
        _nav_has_waypoint = false;
        _task->showAlert("WP cleared", 800);
      } else {
        _max_speed = 0;
        _odometer = 0;
        _odo_last = 0;
        _odo_last_lat = 0;
        _odo_last_lon = 0;
        _task->showAlert("Trip reset", 800);
      }
      return true;
    }
#endif
    if (_page == HomePage::PACKETS) {
      int total = _task->_pkt_log_count;
      if (_pkt_detail) {
        if (c == KEY_CANCEL) {
          _pkt_detail = false;
          _pkt_detail_scroll = 0;
          return true;
        }
        if (c == KEY_UP) {
          if (_pkt_detail_scroll > 0) _pkt_detail_scroll--;
          return true;
        }
        if (c == KEY_DOWN) {
          _pkt_detail_scroll++;  // clamped during render
          return true;
        }
      } else if (total > 0) {
        if (c == KEY_ENTER) {
          _pkt_detail = true;
          _pkt_detail_scroll = 0;
          return true;
        }
        if (c == KEY_UP) {
          if (_pkt_sel > 0) _pkt_sel--;
          else enterStatusBar();
          return true;
        }
        if (c == KEY_DOWN) {
          if (_pkt_sel < total - 1) _pkt_sel++;
          else enterStatusBar();
          return true;
        }
      }
    }
#if UI_SENSORS_PAGE == 1
    if (c == KEY_ENTER && _page == HomePage::SENSORS) {
      _task->toggleGPS();
      next_sensors_refresh=0;
      return true;
    }
#endif
    if (c == KEY_ENTER && _page == HomePage::SHUTDOWN) {
      _shutdown_init = true;  // need to wait for button to be released
      return true;
    }
    if (_page == HomePage::RADIO) {
      // SX1262 TX power range: -9 to +22 dBm
      const int8_t TX_PWR_MIN = -9;
      const int8_t TX_PWR_MAX = 22;
      if (_radio_edit_mode) {
        if (c == KEY_UP) {
          if (_radio_edit_power < TX_PWR_MAX) _radio_edit_power++;
          return true;
        }
        if (c == KEY_DOWN) {
          if (_radio_edit_power > TX_PWR_MIN) _radio_edit_power--;
          return true;
        }
        if (c == KEY_ENTER) {
          // Commit: apply to radio and persist
          _node_prefs->tx_power_dbm = _radio_edit_power;
          radio_driver.setTxPower(_node_prefs->tx_power_dbm);
          the_mesh.savePrefs();
          _radio_edit_mode = false;
          _task->showAlert("TX power saved", 600);
          return true;
        }
        if (c == KEY_CANCEL) {
          // Prefs were not touched, so nothing to revert
          _radio_edit_mode = false;
          return true;
        }
      } else {
        if (c == KEY_ENTER) {
          _radio_edit_power = _node_prefs->tx_power_dbm;
          _radio_edit_mode = true;
          return true;
        }
        // CANCEL falls through to default page-exit handler below
      }
    }
    if (_page == HomePage::SETTINGS) {
      uint8_t items[32];
      int n = buildSettings(items);
      clampSettingsSel(items, n);
      uint8_t cur = items[_settings_sel];

      // TX-power edit mode captures all keys while active
      if (_radio_edit_mode) {
        const int8_t TX_PWR_MIN = -9;
        const int8_t TX_PWR_MAX = 22;
        if (c == KEY_UP || c == KEY_RIGHT) { if (_radio_edit_power < TX_PWR_MAX) _radio_edit_power++; return true; }
        if (c == KEY_DOWN || c == KEY_LEFT) { if (_radio_edit_power > TX_PWR_MIN) _radio_edit_power--; return true; }
        if (c == KEY_ENTER) {
          _node_prefs->tx_power_dbm = _radio_edit_power;
          radio_driver.setTxPower(_node_prefs->tx_power_dbm);
          the_mesh.savePrefs();
          _radio_edit_mode = false;
          _task->showAlert("TX power saved", 600);
          return true;
        }
        if (c == KEY_CANCEL) { _radio_edit_mode = false; return true; }
        return true;
      }

      // Navigation skips section headers and read-only info rows
      if (c == KEY_UP) {
        int s = _settings_sel - 1;
        while (s >= 0 && !settingSelectable(items[s])) s--;
        if (s >= 0) _settings_sel = s; else enterStatusBar();
        return true;
      }
      if (c == KEY_DOWN) {
        int s = _settings_sel + 1;
        while (s < n && !settingSelectable(items[s])) s++;
        if (s < n) _settings_sel = s; else enterStatusBar();
        return true;
      }

      // GMT offset: LEFT/RIGHT to adjust
      if (cur == SG_GMT && (c == KEY_LEFT || c == KEY_RIGHT)) {
        if (c == KEY_LEFT && _node_prefs->tz_offset - 1 >= -12) _node_prefs->tz_offset -= 1;
        if (c == KEY_RIGHT && _node_prefs->tz_offset + 1 <= 14) _node_prefs->tz_offset += 1;
        the_mesh.savePrefs();
        char alert[16];
        formatTz(alert, sizeof(alert), "GMT: ");
        _task->showAlert(alert, 800);
        return true;
      }

      if (c == KEY_ENTER) {
        switch (cur) {
          case SG_VOLTAGE:
            _show_voltage = !_show_voltage; _node_prefs->ui_flags = buildUiFlags(); the_mesh.savePrefs();
            _task->showAlert(_show_voltage ? "Voltage: ON" : "Voltage: OFF", 800);
            break;
          case SG_SIGNAL:
            _show_snr = !_show_snr; _node_prefs->ui_flags = buildUiFlags(); the_mesh.savePrefs();
            _task->showAlert(_show_snr ? "Signal: ON" : "Signal: OFF", 800);
            break;
#if ENV_INCLUDE_GPS == 1
          case SG_SPEED:
            _show_speed = !_show_speed; _node_prefs->ui_flags = buildUiFlags(); the_mesh.savePrefs();
            _task->showAlert(_show_speed ? "Speed: ON" : "Speed: OFF", 800);
            break;
#endif
          case SG_GMT:
            if (_node_prefs->tz_offset + 1 <= 14) _node_prefs->tz_offset += 1;
            the_mesh.savePrefs();
            { char a[16]; formatTz(a, sizeof(a), "GMT: "); _task->showAlert(a, 800); }
            break;
#ifdef PIN_BUZZER
          case SG_BUZZER:
            _task->toggleBuzzer();
            break;
#endif
          case SG_BEEP:
            _beep_on_ble = !_beep_on_ble; _node_prefs->ui_flags = buildUiFlags(); the_mesh.savePrefs();
            _task->showAlert(_beep_on_ble ? "Beep w/ BLE: ON" : "Beep w/ BLE: OFF", 800);
            break;
          case SG_TXPOWER:
            _radio_edit_power = _node_prefs->tx_power_dbm; _radio_edit_mode = true;
            break;
#if ENV_INCLUDE_GPS == 1
          case SG_GPS:
            _task->toggleGPS();
            break;
          case SG_MOTION: {
            _motion_mode_setting = (_motion_mode_setting + 1) & 0x03;
            _task->_motion_mode = _motion_mode_setting;
            _node_prefs->ui_flags = buildUiFlags(); the_mesh.savePrefs();
            const char* mm[] = {"Off", "Auto", "Bike", "Drive"};
            if (_motion_mode_setting == 1 && !_task->getGPSState()) {
              _task->showAlert("Auto needs GPS", 1200);
            } else {
              char a[24]; snprintf(a, sizeof(a), "Motion: %s", mm[_motion_mode_setting & 0x03]); _task->showAlert(a, 800);
            }
          } break;
#endif
          case SG_BLE:
            if (_task->isBluetoothEnabled()) _task->disableBluetooth(); else _task->enableBluetooth();
            break;
          case SG_AUTOTX:
            _auto_tx_check = !_auto_tx_check; _task->_auto_tx_enabled = _auto_tx_check;
            _node_prefs->ui_flags = buildUiFlags(); the_mesh.savePrefs();
            _task->showAlert(_auto_tx_check ? "Auto TX: ON" : "Auto TX: OFF", 800);
            break;
          default:
            // read-only info rows (freq/SF/BW/CR/name/version): editable via companion app
            _task->showAlert("Set via app", 800);
            break;
        }
        return true;
      }
      if (c == KEY_CANCEL) {
        _page_active = false;
        return true;
      }
      return true;  // consume remaining keys in settings
    }
    // Generic CANCEL: go back to carousel from any page top level
    if (c == KEY_CANCEL) {
      _page_active = false;
      _nav_screen_lock = false;
      return true;
    }
    return false;
  }
};

class ComposeScreen : public UIScreen {
  static const uint8_t KB_ROWS = 5;
  static const uint8_t KB_COLS = 10;
  static const char KB_CHARS[KB_ROWS * KB_COLS];
  // special keys: \x01=SND, \x02=SHIFT, \x04=ESC (back button = backspace)

  UITask* _task;
  char _compose_buf[MAX_TEXT_LEN];
  uint8_t _compose_len;
  uint8_t _kb_row, _kb_col;
  bool _dm_mode;
  bool _caps;
  ContactInfo _dm_contact;
  int _channel_idx;       // -1 = default (ch 0), >=0 = specific channel
  char _channel_name[32]; // display name for selected channel

public:
  ComposeScreen(UITask* task) : _task(task) {
    reset();
  }

  void reset() {
    _compose_len = 0;
    _compose_buf[0] = '\0';
    _kb_row = 0;
    _kb_col = 0;
    _dm_mode = false;
    _caps = false;  // start lowercase
    _channel_idx = -1;
  }

  void setDMTarget(const ContactInfo& contact) {
    _dm_mode = true;
    _dm_contact = contact;
  }

  void setChannel(int idx, const char* name) {
    _channel_idx = idx;
    strncpy(_channel_name, name, sizeof(_channel_name) - 1);
    _channel_name[sizeof(_channel_name) - 1] = '\0';
  }

  // Pre-fill compose buffer with text (e.g., "@username ")
  void prefill(const char* text) {
    int len = strlen(text);
    if (len >= MAX_TEXT_LEN) len = MAX_TEXT_LEN - 1;
    memcpy(_compose_buf, text, len);
    _compose_buf[len] = '\0';
    _compose_len = len;
  }

  int render(DisplayDriver& display) override {
    // Two-line text area: line 1 = prefix, line 2 = message text
    display.setTextSize(1);
    display.setColor(UIColor::primary_txt);

    // Line 1: prefix (DM:name, #channel, or ">")
    char prefix[32];
    if (_dm_mode) {
      snprintf(prefix, sizeof(prefix), "DM:%s", _dm_contact.name);
    } else if (_channel_idx >= 0) {
      if (_channel_name[0] == '#') {
        snprintf(prefix, sizeof(prefix), "%s", _channel_name);
      } else {
        snprintf(prefix, sizeof(prefix), "#%s", _channel_name);
      }
    } else {
      strcpy(prefix, "> broadcast");
    }
    display.drawTextEllipsized(0, 0, display.width(), prefix);

    // Line 2: message text with cursor, scrolls to show tail
    display.setColor(UIColor::title_txt);
    int avail_w = display.width() - display.getTextWidth("_");
    int start = 0;
    if (_compose_len > 0) {
      int char_w = display.getTextWidth("A");
      int max_chars = (char_w > 0) ? avail_w / char_w : 19;
      if (_compose_len > max_chars) start = _compose_len - max_chars;
    }
    char tail[MAX_TEXT_LEN + 2];
    snprintf(tail, sizeof(tail), "%s_", &_compose_buf[start]);
    display.drawTextEllipsized(0, 10, display.width(), tail);

    // Divider
    display.drawRect(0, 20, display.width(), 1);

    // Keyboard grid (5 rows x 10 cols, compact)
    int cell_w = display.width() / KB_COLS;
    int start_y = 22;
    int row_h = 8;

    for (uint8_t r = 0; r < KB_ROWS; r++) {
      for (uint8_t c = 0; c < KB_COLS; c++) {
        int idx = r * KB_COLS + c;
        int x = c * cell_w;
        int y = start_y + r * row_h;
        bool selected = (r == _kb_row && c == _kb_col);

        if (selected) {
          display.setColor(UIColor::title_txt);
          display.fillRect(x, y, cell_w, row_h);
          display.setColor(UIColor::window_bkg);
        } else {
          display.setColor(UIColor::secondary_txt);
        }

        char ch = KB_CHARS[idx];
        if (ch == '\x01') {
          display.setCursor(x + 1, y + 1);
          display.print("SND");
        } else if (ch == '\x02') {
          display.setCursor(x + 1, y + 1);
          display.print(_caps ? "aa" : "AA");
        } else if (ch == '\x03') {
          display.setCursor(x + 1, y + 1);
          display.print("GP");
        } else if (ch == '\x04') {
          display.setCursor(x + 1, y + 1);
          display.print("ESC");
        } else if (ch == ' ') {
          display.setCursor(x + 2, y + 1);
          display.print("_");
        } else {
          char display_ch = ch;
          if (ch >= 'A' && ch <= 'Z' && !_caps) {
            display_ch = ch + 32;  // lowercase
          }
          char s[2] = { display_ch, '\0' };
          display.setCursor(x + (cell_w - display.getTextWidth(s)) / 2, y + 1);
          display.print(s);
        }
      }
    }
    return 5000;
  }

  bool handleInput(char c) override {
    if (c == KEY_UP) {
      _kb_row = (_kb_row + KB_ROWS - 1) % KB_ROWS;
      return true;
    }
    if (c == KEY_DOWN) {
      _kb_row = (_kb_row + 1) % KB_ROWS;
      return true;
    }
    if (c == KEY_LEFT) {
      _kb_col = (_kb_col + KB_COLS - 1) % KB_COLS;
      return true;
    }
    if (c == KEY_RIGHT) {
      _kb_col = (_kb_col + 1) % KB_COLS;
      return true;
    }
    if (c == KEY_ENTER) {
      char ch = KB_CHARS[_kb_row * KB_COLS + _kb_col];
      if (ch == '\x01') {
        // SND: send the composed message (or save as preset)
        if (_compose_len > 0 && _task->_preset_add_mode) {
          // Save composed text as new preset
          _task->_preset_add_mode = false;
          int slot = findFreePresetSlot();
          if (slot >= 0) {
            strncpy(preset_buf[slot], _compose_buf, PRESET_MAX_LEN - 1);
            preset_buf[slot][PRESET_MAX_LEN - 1] = '\0';
            preset_messages[slot] = preset_buf[slot];
            savePresetsToFile();
            _task->showAlert("Preset saved!", 800);
          }
          reset();
          _task->gotoHomeScreen();
          return true;
        }
        _task->_preset_add_mode = false;  // SND with no text also leaves add mode
        if (_compose_len > 0) {
          if (_dm_mode) {
            uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
            uint32_t expected_ack = 0;
            uint32_t est_timeout = 0;
            int result = the_mesh.sendMessageTracked(_dm_contact, ts, 0, _compose_buf, expected_ack, est_timeout);
            the_mesh.registerExpectedAck(expected_ack, NULL);
            // Note: DM sync to companion app not supported - protocol has no outgoing flag
            _task->addToMsgLog("You", _compose_buf, true, 0, -1, _dm_contact.name, NULL, the_mesh.getLastSentHash(), expected_ack);
            _task->notify(UIEventType::ack);
            _task->showAlert(result > 0 ? "DM Sent!" : "DM failed", 800);
          } else {
            int ch_idx = (_channel_idx >= 0) ? _channel_idx : 0;
            ChannelDetails ch_det;
            if (the_mesh.getChannel(ch_idx, ch_det)) {
              uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
              bool ok = the_mesh.sendGroupMessage(ts, ch_det.channel,
                            the_mesh.getNodePrefs()->node_name, _compose_buf, _compose_len);
              the_mesh.queueSentChannelMessage(ch_idx, ts, _compose_buf, _compose_len);
              _task->addToMsgLog("You", _compose_buf, true, 0, ch_idx, NULL, NULL, the_mesh.getLastSentHash());
              _task->notify(UIEventType::ack);
              _task->showAlert(ok ? "Sent!" : "Send failed", 800);
            } else {
              _task->showAlert("No channel", 800);
            }
          }
        }
        // Save target info before reset clears it
        int ret_ch = _dm_mode ? -1 : ((_channel_idx >= 0) ? _channel_idx : 0);
        char ret_dm[24] = "";
        if (_dm_mode) strncpy(ret_dm, _dm_contact.name, 23);
        reset();
        _task->gotoMessagesScreenFiltered(ret_ch, ret_dm[0] ? ret_dm : NULL);
        return true;
      }
      if (ch == '\x02') {
        // SHIFT: toggle caps
        _caps = !_caps;
        return true;
      }
      if (ch == '\x03') {
        // GPS paste: append current coordinates to compose buffer
#if ENV_INCLUDE_GPS == 1
        LocationProvider* nmea = sensors.getLocationProvider();
        if (nmea != NULL && nmea->isValid()) {
          char gps_str[32];
          snprintf(gps_str, sizeof(gps_str), "%.6f,%.6f",
                   nmea->getLatitude() / 1000000.0, nmea->getLongitude() / 1000000.0);
          int gps_len = strlen(gps_str);
          for (int gi = 0; gi < gps_len && _compose_len < MAX_TEXT_LEN - 1; gi++) {
            _compose_buf[_compose_len++] = gps_str[gi];
          }
          _compose_buf[_compose_len] = '\0';
        } else {
          _task->showAlert("No GPS fix", 800);
        }
#else
        _task->showAlert("GPS not enabled", 800);
#endif
        return true;
      }
      if (ch == '\x04') {
        // ESC: exit compose immediately
        _task->_preset_add_mode = false;
        reset();
        _task->gotoHomeScreen();
        return true;
      }
      // Append character (apply case for letters)
      if (_compose_len < MAX_TEXT_LEN - 1) {
        char typed = ch;
        if (ch >= 'A' && ch <= 'Z' && !_caps) {
          typed = ch + 32;  // lowercase
        }
        _compose_buf[_compose_len++] = typed;
        _compose_buf[_compose_len] = '\0';
      }
      return true;
    }
    if (c == KEY_CANCEL) {
      // Backspace, or cancel if empty
      if (_compose_len > 0) {
        _compose_len--;
        _compose_buf[_compose_len] = '\0';
      } else {
        _task->_preset_add_mode = false;
        reset();
        _task->gotoHomeScreen();
      }
      return true;
    }
    return false;
  }
};

class ContactSelectScreen : public UIScreen {
  UITask* _task;
  uint8_t _contact_sel;
  int _num_filtered;
  bool _gps_mode;  // true = send GPS DM, false = compose DM

  // Filtered index map: maps display position -> actual contact index
  // Only includes ADV_TYPE_CHAT contacts (not repeaters, rooms, sensors)
  #define MAX_FILTERED_CONTACTS 64
  uint16_t _filtered[MAX_FILTERED_CONTACTS];

  void rebuildFiltered() {
    _num_filtered = 0;
    int total = the_mesh.getNumContacts();
    ContactInfo ci;
    for (int i = 0; i < total && _num_filtered < MAX_FILTERED_CONTACTS; i++) {
      if (the_mesh.getSavedContact(i, ci) && ci.type == ADV_TYPE_CHAT) {
        _filtered[_num_filtered++] = i;
      }
    }
    if (_contact_sel >= _num_filtered) _contact_sel = 0;
  }

public:
  ContactSelectScreen(UITask* task) : _task(task), _contact_sel(0), _num_filtered(0), _gps_mode(false) {}

  void setGPSMode(bool gps) { _gps_mode = gps; }

  int render(DisplayDriver& display) override {
    rebuildFiltered();

    display.setTextSize(1);
    display.setColor(UIColor::title_txt);
    char hdr[32];
    if (_gps_mode) {
      snprintf(hdr, sizeof(hdr), "-- GPS DM (%d) --", _num_filtered);
    } else {
      snprintf(hdr, sizeof(hdr), "-- Contacts (%d) --", _num_filtered);
    }
    display.drawTextCentered(display.width() / 2, 18, hdr);

    if (_num_filtered == 0) {
      display.setColor(UIColor::secondary_txt);
      display.drawTextCentered(display.width() / 2, 38, "No contacts");
    } else {
      int visible = 3;
      int scroll_top = 0;
      if (_contact_sel >= visible) scroll_top = _contact_sel - visible + 1;
      if (scroll_top > _num_filtered - visible) scroll_top = _num_filtered - visible;
      if (scroll_top < 0) scroll_top = 0;

      int y = 30;
      ContactInfo ci;
      for (int i = scroll_top; i < scroll_top + visible && i < _num_filtered; i++, y += 10) {
        if (i == _contact_sel) {
          display.setColor(UIColor::title_txt);
          display.setCursor(0, y);
          display.print(">");
        }
        display.setColor(i == _contact_sel ? UIColor::title_txt : UIColor::secondary_txt);
        if (the_mesh.getSavedContact(_filtered[i], ci)) {
          // Ellipsize: a long name must not wrap onto the row below
          display.drawTextEllipsized(8, y, display.width() - 8, ci.name);
        }
      }
    }
    return 5000;
  }

  bool handleInput(char c) override {
    if (_num_filtered == 0) {
      if (c == KEY_CANCEL || c == KEY_ENTER) {
        _task->_preset_pending = false;
        _task->gotoHomeScreen();
        return true;
      }
      return false;
    }
    if (c == KEY_UP) {
      _contact_sel = (_contact_sel + _num_filtered - 1) % _num_filtered;
      return true;
    }
    if (c == KEY_DOWN) {
      _contact_sel = (_contact_sel + 1) % _num_filtered;
      return true;
    }
    if (c == KEY_ENTER) {
      ContactInfo ci;
      if (the_mesh.getSavedContact(_filtered[_contact_sel], ci)) {
        if (_task->_preset_pending) {
          // Send pending preset as DM to selected contact
          _task->sendPresetDM(ci);
        } else if (_gps_mode) {
          _task->sendGPSDM(ci);
        } else {
          _task->startDMCompose(ci);
        }
      }
      return true;
    }
    if (c == KEY_CANCEL) {
      _task->_preset_pending = false;
      _task->gotoHomeScreen();
      return true;
    }
    return false;
  }
};

class ChannelSelectScreen : public UIScreen {
  UITask* _task;
  uint8_t _channel_sel;
  int _num_channels;

public:
  ChannelSelectScreen(UITask* task) : _task(task), _channel_sel(0), _num_channels(0) {}

  int render(DisplayDriver& display) override {
    // Count available channels
    _num_channels = 0;
    ChannelDetails ch;
    while (_num_channels < 40 && the_mesh.getChannel(_num_channels, ch)) {
      _num_channels++;
    }

    display.setTextSize(1);
    display.setColor(UIColor::title_txt);
    char hdr[32];
    snprintf(hdr, sizeof(hdr), "-- Channels (%d) --", _num_channels);
    display.drawTextCentered(display.width() / 2, 18, hdr);

    if (_num_channels == 0) {
      display.setColor(UIColor::secondary_txt);
      display.drawTextCentered(display.width() / 2, 38, "No channels");
    } else {
      if (_channel_sel >= _num_channels) _channel_sel = 0;
      int visible = 3;
      int scroll_top = 0;
      if (_channel_sel >= visible) scroll_top = _channel_sel - visible + 1;
      if (scroll_top > _num_channels - visible) scroll_top = _num_channels - visible;
      if (scroll_top < 0) scroll_top = 0;

      int y = 30;
      for (int i = scroll_top; i < scroll_top + visible && i < _num_channels; i++, y += 10) {
        if (i == _channel_sel) {
          display.setColor(UIColor::title_txt);
          display.setCursor(0, y);
          display.print(">");
        }
        display.setColor(i == _channel_sel ? UIColor::title_txt : UIColor::secondary_txt);
        ChannelDetails cd;
        if (the_mesh.getChannel(i, cd)) {
          // Ellipsize: a long channel name must not wrap onto the row below
          if (cd.name[0] == '#') {
            display.drawTextEllipsized(8, y, display.width() - 8, cd.name);
          } else {
            char label[36];
            snprintf(label, sizeof(label), "#%s", cd.name);
            display.drawTextEllipsized(8, y, display.width() - 8, label);
          }
        }
      }
    }
    return 5000;
  }

  bool handleInput(char c) override {
    if (_num_channels == 0) {
      if (c == KEY_CANCEL || c == KEY_ENTER) {
        _task->_preset_pending = false;
        _task->gotoHomeScreen();
        return true;
      }
      return false;
    }
    if (c == KEY_UP) {
      _channel_sel = (_channel_sel + _num_channels - 1) % _num_channels;
      return true;
    }
    if (c == KEY_DOWN) {
      _channel_sel = (_channel_sel + 1) % _num_channels;
      return true;
    }
    if (c == KEY_ENTER) {
      if (_task->_preset_pending) {
        // Send pending preset to selected channel
        _task->sendPresetToChannel(_channel_sel);
        return true;
      }
      ChannelDetails cd;
      if (the_mesh.getChannel(_channel_sel, cd)) {
        _task->startChannelCompose(_channel_sel, cd.name);
      }
      return true;
    }
    if (c == KEY_CANCEL) {
      _task->_preset_pending = false;
      _task->gotoHomeScreen();
      return true;
    }
    return false;
  }
};

// QWERTY keyboard layout
// \x01=SND  \x02=SHIFT  \x04=ESC  (back button = backspace)
const char ComposeScreen::KB_CHARS[KB_ROWS * KB_COLS] = {
  'Q','W','E','R','T','Y','U','I','O','P',
  'A','S','D','F','G','H','J','K','L',' ',
  'Z','X','C','V','B','N','M',',','.','-',
  '0','1','2','3','4','5','6','7','8','9',
  '\x02','@','!','?','#','\'',':','\x03','\x04','\x01'
};

void UITask::begin(DisplayDriver* display, SensorManager* sensors, NodePrefs* node_prefs, MultiSerialInterface* serial,
                   BaseChatMesh*, uint32_t, const char*, const char*)
{
  _display = display;
  _sensors = sensors;
  _interfaceManager = serial;

#if defined(PIN_USER_BTN)
  user_btn.begin();
#endif
#if defined(PIN_USER_BTN_ANA)
  analog_btn.begin();
#endif

  _node_prefs = node_prefs;
  extendAutoOff();
  _auto_tx_enabled = !(node_prefs->ui_flags & 0x10);
#if MESHWX_WEATHER
  _wx.begin(node_prefs);
#endif
  _motion_mode = (node_prefs->ui_flags >> 5) & 0x03;
  _discovery_sweep_time = millis() + 30000;  // first sweep 30s after boot

  if (_display != NULL) {
    _display->turnOn();
  }

#ifdef PIN_BUZZER
  buzzer.begin();
  buzzer.quiet(_node_prefs->buzzer_quiet);
  buzzer.startup();
#endif

#ifdef PIN_VIBRATION
  vibration.begin();
#endif

  ui_started_at = millis();
  _alert_expiry = 0;

  loadPresetsFromFile();
  loadKnownRepeaters(this);

#if defined(NRF52_PLATFORM)
  // Hardware watchdog: reboot if the main loop wedges for 30s. It's clocked off
  // LFCLK, so System OFF (hibernate) stops it, and the Adafruit bootloader feeds
  // enabled WDT channels during DFU. The WDT survives soft resets — if it's already
  // running, config writes are ignored but feeding RR[0] still works.
  if (!NRF_WDT->RUNSTATUS) {
    NRF_WDT->CONFIG = (WDT_CONFIG_SLEEP_Run << WDT_CONFIG_SLEEP_Pos) |
                      (WDT_CONFIG_HALT_Pause << WDT_CONFIG_HALT_Pos);
    NRF_WDT->CRV = 30 * 32768;   // 30 seconds
    NRF_WDT->RREN = WDT_RREN_RR0_Msk;
    NRF_WDT->TASKS_START = 1;
  }
#endif

  splash = new SplashScreen(this);
  home = new HomeScreen(this, &rtc_clock, sensors, node_prefs);
  compose = new ComposeScreen(this);
  contact_select = new ContactSelectScreen(this);
  channel_select = new ChannelSelectScreen(this);
  setCurrScreen(splash);
}

void UITask::showAlert(const char* text, int duration_millis) {
  StrHelper::strncpy(_alert, text, sizeof(_alert));
  _alert_expiry = millis() + duration_millis;
}

// Toggle the repeater watch for a signal entry. Watching needs a confirmed multi-byte
// identity (>= 3 hash bytes, or a 1-byte prefix that's unique in the contacts DB) —
// we never watch a guess. Returns false if the identity is too ambiguous to watch.
bool UITask::setWatchedSignal(const SignalEntry& se, bool on) {
  const uint8_t* h = (se.id_len >= 1) ? se.id_hash : &se.id;
  uint8_t hl = (se.id_len >= 1) ? se.id_len : 1;
  ContactInfo ci;
  if (hl < 3) {
    if (the_mesh.lookupUniqueContact(h, hl, ci) == 1) { h = ci.id.pub_key; hl = 3; }
    else if (on) return false;   // ambiguous/unknown — refuse
  }
  if (on) rememberRepeaterHash(h, hl);
  int i = findKnownRepeater(h, hl);
  if (i < 0) return false;
  if (_known_rpts[i].watched != (on ? 1 : 0)) {
    _known_rpts[i].watched = on ? 1 : 0;
    _known_rpts[i].watch_state = 0;
    _known_rpts[i].last_alert = 0;
    _known_dirty = true;
  }
  return true;
}

void UITask::notify(UIEventType t) {
#if defined(PIN_BUZZER)
switch(t){
  case UIEventType::contactMessage:
    // gemini's pick
    buzzer.play("MsgRcv3:d=4,o=6,b=200:32e,32g,32b,16c7");
    break;
  case UIEventType::channelMessage:
    buzzer.play("kerplop:d=16,o=6,b=120:32g#,32c#");
    break;
  case UIEventType::ack:
    buzzer.play("ack:d=32,o=8,b=120:c");
    break;
  case UIEventType::roomMessage:
  case UIEventType::newContactMessage:
  case UIEventType::none:
  default:
    break;
}
#endif

#ifdef PIN_VIBRATION
  // Trigger vibration for all UI events except none
  if (t != UIEventType::none) {
    vibration.trigger();
  }
#endif
}


// Beep/vibrate for messages: only while no app is connected, unless "Beep w/ BLE" is on
bool UITask::shouldBeep() const {
  return (!hasConnection() || (_node_prefs->ui_flags & 0x08)) && !_node_prefs->buzzer_quiet;
}

void UITask::onMessageRecv(mesh::Packet *pkt, const ContactInfo &from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) {
  // we only want to show text messages on display, not cli data
  if (!(txt_type == TXT_TYPE_PLAIN || txt_type == TXT_TYPE_SIGNED_PLAIN)) return;

  newMsg(pkt->isRouteFlood() ? pkt->path_len : 0xFF, from.name, text, -1, pkt->path);
  // Gate beep/vibration by iOS-synced notification rules (per-contact rule, falling back to global)
  if (the_mesh.shouldNotifyForContact(from.id.pub_key, text) && shouldBeep()) {
    notify(UIEventType::contactMessage);
  }
}

void UITask::onChannelMessageRecv(mesh::Packet *pkt, ChannelDetails& channel_details, const char* text) {
  int channel_idx = the_mesh.findChannelIdx(channel_details.channel);
  newMsg(pkt->isRouteFlood() ? pkt->path_len : 0xFF, channel_details.name, text, channel_idx, pkt->path);
  // Gate beep/vibration by iOS-synced notification rules (per-channel rule, falling back to global)
  if (the_mesh.shouldNotifyForChannel(channel_idx, text) && shouldBeep()) {
    notify(UIEventType::channelMessage);
  }
}

void UITask::onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t* path) {
  if (!hasConnection()) notify(UIEventType::newContactMessage);
}

void UITask::newMsg(uint8_t path_len, const char* from_name, const char* text, int channel_idx, const uint8_t* path) {
  _unread_ui++;

  // For DMs (path_len=0xFF), from_name is the contact name
  // For channel msgs (channel_idx>=0), from_name is the channel name
  const char* dm_contact = (channel_idx < 0) ? from_name : NULL;
  addToMsgLog(from_name, text, false, path_len, channel_idx, dm_contact, path);
  // Don't switch screens — just update unread count (shown in envelope icon)
  // User navigates to Messages themselves via status bar shortcut or carousel

  if (_display != NULL) {
    if (!_display->isOn() && !hasConnection()) {
      _display->turnOn();
    }
    if (_display->isOn()) {
    extendAutoOff();  // extend the auto-off timer
    _next_refresh = 100;  // trigger refresh
    }
  }
}

void UITask::userLedHandler() {
#ifdef PIN_STATUS_LED
  int cur_time = millis();
  if (cur_time > next_led_change) {
    if (led_state == 0) {
      led_state = 1;
      if (_unread_ui > 0) {
        last_led_increment = LED_ON_MSG_MILLIS;
      } else {
        last_led_increment = LED_ON_MILLIS;
      }
      next_led_change = cur_time + last_led_increment;
    } else {
      led_state = 0;
      next_led_change = cur_time + LED_CYCLE_MILLIS - last_led_increment;
    }
    digitalWrite(PIN_STATUS_LED, led_state == LED_STATE_ON);
  }
#endif
}

void UITask::setCurrScreen(UIScreen* c) {
  curr = c;
  _next_refresh = 100;
}

#if MESHWX_WEATHER
void UITask::gotoWeatherAlerts() {
  if (curr != home) return;   // composing or picking something: leave it be
  HomeScreen* hs = (HomeScreen*)home;
  if (hs->isInSubState()) return;
  hs->_launcher_active = false;
  hs->_sb_active = false;
  hs->_page = HomeScreen::WEATHER;
  hs->_page_active = true;
  hs->_wx_view = HomeScreen::WXV_ALERTS;
  hs->_wx_sel = 0;
  hs->_wx_detail = false;
  setCurrScreen(home);
}
#endif

void UITask::gotoMessagesScreen() {
  HomeScreen* hs = (HomeScreen*)home;
  hs->_page = HomeScreen::MESSAGES;
  hs->_page_active = true;
  hs->_msg_sel = 0xFF;  // clamp to newest (bottom) on render
  hs->_msg_sel_prev = 0xFF;
  hs->_msg_scroll_px = 0;
  hs->_msg_vscroll = 0;
  hs->_msg_filter = 0;
  hs->_msg_compose_menu = false;
  hs->_msg_target_menu = false;
  setCurrScreen(home);
}

void UITask::gotoMessagesScreenFiltered(int channel_idx, const char* dm_name) {
  HomeScreen* hs = (HomeScreen*)home;
  hs->_page = HomeScreen::MESSAGES;
  hs->_page_active = true;
  hs->_msg_sel = 0xFF;
  hs->_msg_sel_prev = 0xFF;
  hs->_msg_scroll_px = 0;
  hs->_msg_vscroll = 0;
  hs->_msg_compose_menu = false;
  hs->_msg_target_menu = false;
  // Rebuild filters and find the matching tab
  hs->rebuildMsgFilters();
  hs->_msg_filter = 0;  // default to "All"
  for (int i = 1; i < hs->_msg_filter_count; i++) {
    int fval = hs->_msg_filter_channels[i];
    if (channel_idx >= 0 && fval == channel_idx) {
      hs->_msg_filter = i;
      break;
    }
    if (dm_name && fval <= -2) {
      int dm_idx = -fval - 2;
      if (dm_idx >= 0 && dm_idx < 4 && strcmp(hs->_msg_filter_dm_names[dm_idx], dm_name) == 0) {
        hs->_msg_filter = i;
        break;
      }
    }
  }
  setCurrScreen(home);
}

void UITask::gotoComposeScreen() {
  ((ComposeScreen*)compose)->reset();
  setCurrScreen(compose);
}

void UITask::gotoContactSelect(bool gps_mode) {
  ((ContactSelectScreen*)contact_select)->setGPSMode(gps_mode);
  setCurrScreen(contact_select);
}

void UITask::gotoChannelSelect() {
  setCurrScreen(channel_select);
}

void UITask::startDMCompose(const ContactInfo& contact, const char* prefill_text) {
  ((ComposeScreen*)compose)->reset();
  ((ComposeScreen*)compose)->setDMTarget(contact);
  if (prefill_text) ((ComposeScreen*)compose)->prefill(prefill_text);
  setCurrScreen(compose);
}

void UITask::startChannelCompose(int channel_idx, const char* channel_name, const char* prefill_text) {
  ((ComposeScreen*)compose)->reset();
  ((ComposeScreen*)compose)->setChannel(channel_idx, channel_name);
  if (prefill_text) ((ComposeScreen*)compose)->prefill(prefill_text);
  setCurrScreen(compose);
}

void UITask::sendGPSDM(const ContactInfo& contact) {
#if ENV_INCLUDE_GPS == 1
  LocationProvider* nmea = _sensors->getLocationProvider();
  if (nmea != NULL && nmea->isValid()) {
    char gps_text[48];
    snprintf(gps_text, sizeof(gps_text), "GPS: %.6f, %.6f",
             nmea->getLatitude() / 1000000.0, nmea->getLongitude() / 1000000.0);
    uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
    uint32_t expected_ack = 0;
    uint32_t est_timeout = 0;
    int result = the_mesh.sendMessageTracked(contact, ts, 0, gps_text, expected_ack, est_timeout);
    the_mesh.registerExpectedAck(expected_ack, NULL);
    // Note: DM sync to companion app not supported - protocol has no outgoing flag
    addToMsgLog("You", gps_text, true, 0, -1, contact.name, NULL, the_mesh.getLastSentHash(), expected_ack);
    notify(UIEventType::ack);
    showAlert(result > 0 ? "GPS DM Sent!" : "GPS DM failed", 800);
    gotoMessagesScreenFiltered(-1, contact.name);
    return;
  } else {
    showAlert("No GPS fix", 800);
  }
#else
  showAlert("GPS not enabled", 800);
#endif
  gotoHomeScreen();
}

void UITask::sendPresetToChannel(int channel_idx) {
  if (!_preset_pending || _pending_preset[0] == '\0') {
    _preset_pending = false;
    gotoHomeScreen();
    return;
  }
  ChannelDetails ch;
  if (the_mesh.getChannel(channel_idx, ch)) {
    uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
    bool ok = the_mesh.sendGroupMessage(ts, ch.channel,
                  the_mesh.getNodePrefs()->node_name, _pending_preset, strlen(_pending_preset));
    the_mesh.queueSentChannelMessage(channel_idx, ts, _pending_preset, strlen(_pending_preset));
    addToMsgLog("You", _pending_preset, true, 0, channel_idx, NULL, NULL, the_mesh.getLastSentHash());
    notify(UIEventType::ack);
    showAlert(ok ? "Sent!" : "Send failed", 800);
  } else {
    showAlert("No channel", 800);
  }
  _preset_pending = false;
  gotoMessagesScreenFiltered(channel_idx, NULL);
}

void UITask::sendPresetDM(const ContactInfo& contact) {
  if (!_preset_pending || _pending_preset[0] == '\0') {
    _preset_pending = false;
    gotoHomeScreen();
    return;
  }
  uint32_t ts = the_mesh.getRTCClock()->getCurrentTimeUnique();
  uint32_t expected_ack = 0;
  uint32_t est_timeout = 0;
  int result = the_mesh.sendMessageTracked(contact, ts, 0, _pending_preset, expected_ack, est_timeout);
  the_mesh.registerExpectedAck(expected_ack, NULL);
  addToMsgLog("You", _pending_preset, true, 0, -1, contact.name, NULL, the_mesh.getLastSentHash(), expected_ack);
  notify(UIEventType::ack);
  showAlert(result > 0 ? "DM Sent!" : "DM failed", 800);
  _preset_pending = false;
  gotoMessagesScreenFiltered(-1, contact.name);
}

void UITask::logPacket(uint8_t payload_type, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4, uint8_t route_type, uint8_t payload_len) {
  // path_len is the encoded packet path_length byte: low 6 bits = hop count, top 2 bits = hash_size - 1
  uint8_t hop_count = path_len & 0x3F;
  uint8_t hash_size = (path_len >> 6) + 1;
  auto& entry = _pkt_log[_pkt_log_next];
  entry.payload_type = payload_type;
  entry.first_hop = (hop_count > 0 && path != NULL) ? path[(hop_count - 1) * hash_size] : 0;
  entry.rssi = rssi;
  entry.snr_x4 = snr_x4;
  entry.timestamp = millis();
  entry.route_type = route_type;
  entry.payload_len = payload_len;
  entry.path_hash_size = hash_size;
  // Store as many complete hops as fit in entry.path[] buffer
  uint8_t max_hops = sizeof(entry.path) / hash_size;
  uint8_t stored = (hop_count > max_hops) ? max_hops : hop_count;
  entry.path_len = stored;
  if (path != NULL && stored > 0) {
    memcpy(entry.path, path, (size_t)stored * hash_size);
  }
  _pkt_log_next = (_pkt_log_next + 1) % PACKET_LOG_SIZE;
  if (_pkt_log_count < PACKET_LOG_SIZE) _pkt_log_count++;
}

void UITask::addToMsgLog(const char* origin, const char* text, bool is_sent, uint8_t path_len, int channel_idx, const char* contact_name, const uint8_t* path, const uint8_t* packet_hash, uint32_t expected_ack) {
  // When the log is full the oldest message is overwritten and the rest move down one:
  // keep the list cursor, or an open detail view (and its reply target), on the same message.
  HomeScreen* hs = (HomeScreen*)home;
  if (hs && hs->_msg_sel != 0xFF && _msg_log_count == MSG_LOG_SIZE && hs->msgPassesFilter(MSG_LOG_SIZE - 1)) {
    if (hs->_msg_sel > 0) {
      hs->_msg_sel--;
    } else if (hs->_msg_detail) {   // the open message itself is going away
      hs->_msg_detail = false;
      hs->_msg_reply_menu = false;
      hs->_msg_detail_scroll = 0;
      hs->_path_sel = -1;
    }
  }

  auto& entry = _msg_log[_msg_log_next];
  entry.timestamp = the_mesh.getRTCClock()->getCurrentTime();
  strncpy(entry.origin, origin, sizeof(entry.origin) - 1);
  entry.origin[sizeof(entry.origin) - 1] = '\0';
  strncpy(entry.text, text, sizeof(entry.text) - 1);
  entry.text[sizeof(entry.text) - 1] = '\0';
  entry.is_sent = is_sent;
  // path_len is the encoded packet path_length byte: low 6 bits = hop count, top 2 bits = hash_size - 1
  // 0xFF is the DM sentinel; we store decoded hop count in entry.path_len (or 0xFF for DM)
  uint8_t hop_count = (path_len == 0xFF) ? 0 : (path_len & 0x3F);
  uint8_t hash_size = (path_len == 0xFF) ? 1 : ((path_len >> 6) + 1);
  entry.path_len = (path_len == 0xFF) ? 0xFF : hop_count;
  entry.path_hash_size = hash_size;
  entry.channel_idx = channel_idx;
  if (contact_name) {
    strncpy(entry.contact_name, contact_name, sizeof(entry.contact_name) - 1);
    entry.contact_name[sizeof(entry.contact_name) - 1] = '\0';
  } else {
    entry.contact_name[0] = '\0';
  }
  // Store full hash bytes for each hop so the detail view can show 2-/3-byte hashes
  uint16_t total_bytes = (uint16_t)hop_count * hash_size;
  if (path && hop_count > 0 && total_bytes <= sizeof(entry.path)) {
    memcpy(entry.path, path, total_bytes);
    // zero remainder so trailing bytes don't show garbage
    if (total_bytes < sizeof(entry.path)) {
      memset(entry.path + total_bytes, 0, sizeof(entry.path) - total_bytes);
    }
  } else {
    memset(entry.path, 0, sizeof(entry.path));
  }
  if (!is_sent) {
    entry.rssi = (int16_t)radio_driver.getLastRSSI();
    entry.snr_x4 = (int8_t)(radio_driver.getLastSNR() * 4.0f);
  } else {
    entry.rssi = 0;
    entry.snr_x4 = 0;
  }
  // Repeat tracking for sent messages
  if (is_sent && packet_hash) {
    memcpy(entry.packet_hash, packet_hash, MAX_HASH_SIZE);
  } else {
    memset(entry.packet_hash, 0, MAX_HASH_SIZE);
  }
  entry.heard_repeats = 0;
  entry.repeat_rssi = 0;
  entry.repeat_snr_x4 = 0;
  entry.repeat_path_len = 0;
  memset(entry.repeat_path, 0, sizeof(entry.repeat_path));
  memset(entry.repeat_path_rssi, 0, sizeof(entry.repeat_path_rssi));
  memset(entry.repeat_path_snr_x4, 0, sizeof(entry.repeat_path_snr_x4));
  entry.tx_count = 1;
  // Cancel any in-flight auto-ping when sending (don't wipe signal entries)
  if (is_sent) {
    _auto_ping_queue_count = 0;
    _auto_ping_next = 0;
    _auto_ping_pending = false;
  }
  entry.expected_ack = expected_ack;
  entry.delivered = false;

  _msg_log_next = (_msg_log_next + 1) % MSG_LOG_SIZE;
  if (_msg_log_count < MSG_LOG_SIZE) _msg_log_count++;
}

void UITask::updateMsgLogRetry(const char* text, const char* contact_name, const uint8_t* packet_hash, uint32_t expected_ack) {
  for (int i = 0; i < _msg_log_count; i++) {
    int idx = (_msg_log_next - 1 - i + MSG_LOG_SIZE) % MSG_LOG_SIZE;
    auto& entry = _msg_log[idx];
    if (!entry.is_sent) continue;
    if (entry.channel_idx >= 0) continue; // skip channel messages
    if (contact_name && strcmp(entry.contact_name, contact_name) != 0) continue;
    if (strcmp(entry.text, text) != 0) continue;
    // Found matching entry — update for retry
    if (packet_hash) memcpy(entry.packet_hash, packet_hash, MAX_HASH_SIZE);
    entry.expected_ack = expected_ack;
    entry.tx_count++;
    entry.heard_repeats = 0;
    entry.repeat_path_len = 0;
    entry.delivered = false;
    return;
  }
  // No match found — add as new entry
  addToMsgLog("You", text, true, 0, -1, contact_name, NULL, packet_hash, expected_ack);
}

void UITask::onAckReceived(uint32_t ack_hash, int16_t rssi, int8_t snr_x4) {
  if (ack_hash == 0) return;
  for (int i = 0; i < _msg_log_count; i++) {
    int idx = (_msg_log_next - 1 - i + MSG_LOG_SIZE) % MSG_LOG_SIZE;
    auto& entry = _msg_log[idx];
    if (!entry.is_sent) continue;
    if (entry.channel_idx >= 0) continue;
    if (entry.expected_ack == ack_hash) {
      entry.delivered = true;
      if (rssi != 0) {
        entry.rssi = rssi;
        entry.snr_x4 = snr_x4;
      }
      return;
    }
  }
}

void UITask::matchRxPacket(const uint8_t* packet_hash, uint8_t path_len, const uint8_t* path, int16_t rssi, int8_t snr_x4) {
  for (int i = 0; i < _msg_log_count; i++) {
    int idx = (_msg_log_next - 1 - i + MSG_LOG_SIZE) % MSG_LOG_SIZE;
    auto& entry = _msg_log[idx];
    if (!entry.is_sent) continue;
    // Check if packet_hash is non-zero (was stored)
    bool has_hash = false;
    for (int j = 0; j < MAX_HASH_SIZE; j++) {
      if (entry.packet_hash[j] != 0) { has_hash = true; break; }
    }
    if (!has_hash) continue;
    if (memcmp(entry.packet_hash, packet_hash, MAX_HASH_SIZE) == 0) {
      if (entry.heard_repeats < 255) entry.heard_repeats++;
      entry.repeat_rssi = rssi;
      entry.repeat_snr_x4 = snr_x4;
      // path_len is the encoded packet path_length byte: low 6 bits = hop count, top 2 bits = hash_size - 1
      uint8_t hop_count = path_len & 0x3F;
      uint8_t hash_size = (path_len >> 6) + 1;
      // Hash size is preserved across all retransmissions of the same message; set on first arrival
      if (entry.repeat_path_len == 0) entry.repeat_path_hash_size = hash_size;
      // Max unique entries that fit in repeat_path[] given the hash size
      uint8_t max_entries = sizeof(entry.repeat_path) / hash_size;
      // Accumulate unique repeater hashes from this path, with per-repeater signal
      // Hop order: hop 0 = first hop from sender (furthest), hop last = direct to us
      int last_hop = (int)hop_count - 1;
      for (int p = 0; p < hop_count; p++) {
        const uint8_t* hop_hash = &path[p * hash_size];
        // Check if this repeater hash is already stored
        bool found = false;
        for (int r = 0; r < entry.repeat_path_len; r++) {
          if (memcmp(&entry.repeat_path[r * hash_size], hop_hash, hash_size) == 0) {
            // Update signal only for last hop (direct transmitter to us)
            if (p == last_hop) {
              entry.repeat_path_rssi[r] = rssi;
              entry.repeat_path_snr_x4[r] = snr_x4;
            }
            found = true;
            break;
          }
        }
        if (!found && entry.repeat_path_len < max_entries && entry.repeat_path_len < MAX_PATH_SIZE) {
          int idx = entry.repeat_path_len++;
          memcpy(&entry.repeat_path[idx * hash_size], hop_hash, hash_size);
          // Only last hop has measurable signal (direct transmitter to us)
          if (p == last_hop) {
            entry.repeat_path_rssi[idx] = rssi;
            entry.repeat_path_snr_x4[idx] = snr_x4;
          } else {
            entry.repeat_path_rssi[idx] = 0;
            entry.repeat_path_snr_x4[idx] = 0;
          }
        }
      }
      // Merge retransmission RX data into existing signal entries
      for (int r = 0; r < entry.repeat_path_len; r++) {
        if (entry.repeat_path_snr_x4[r] == 0) continue;
        uint8_t rid = entry.repeat_path[r * hash_size];  // first byte of stored hash
        int idx = -1;
        for (int s = 0; s < _signal_count; s++) {
          if (_signals[s].id == rid) { idx = s; break; }
        }
        if (idx < 0 && _signal_count < SIGNAL_MAX) {
          idx = _signal_count++;
          setSignalHash(_signals[idx], &entry.repeat_path[r * hash_size], hash_size);
          // Re-adopt a remembered multi-byte hash (from the persisted cache) so the
          // entry doesn't start out ambiguous after pruning or a reboot. Only when
          // exactly ONE cached repeater has this first byte — never guess.
          {
            int kidx = -1;
            if (knownMatchesByFirstByte(rid, &kidx) == 1 &&
                _known_rpts[kidx].len > _signals[idx].id_len) {
              setSignalHash(_signals[idx], _known_rpts[kidx].hash, _known_rpts[kidx].len);
            }
          }
          _signals[idx].has_tx = false;
          _signals[idx].tx_failed = false;
          _signals[idx].tx_snr_x4 = 0;
          _signals[idx].rx_count = 0;
          _signals[idx].tx_count = 0;
          _signals[idx].last_rtt_ms = 0;
          _signals[idx].fail_count = 0;
          _signals[idx].last_fail_time = 0;
          _signals[idx].last_ping_time = 0;
        }
        if (idx >= 0) {
          _signals[idx].rx_snr_x4 = entry.repeat_path_snr_x4[r];
          _signals[idx].has_rx = true;
          _signals[idx].last_heard = millis();
          _signals[idx].rx_count++;
        }
      }
      if (_signal_count > 0) {
        _signal_time = millis();
      }
      // Add heard repeaters to auto-ping queue (accumulate, don't reset in-flight pings)
      bool was_empty = (_auto_ping_queue_count == 0);
      for (int r = 0; r < entry.repeat_path_len && _auto_ping_queue_count < AUTO_PING_QUEUE_MAX; r++) {
        if (entry.repeat_path_snr_x4[r] != 0) {
          uint8_t rid = entry.repeat_path[r * hash_size];  // first byte of this entry's hash
          bool dup = false;
          for (int q = 0; q < _auto_ping_queue_count; q++) {
            if (_auto_ping_queue[q] == rid) { dup = true; break; }
          }
          if (!dup) {
            _auto_ping_queue[_auto_ping_queue_count++] = rid;
          }
        }
      }
      if (was_empty && _auto_ping_queue_count > 0) {
        // Starting a fresh cycle: reset the cursor too. Without this, a stale
        // _auto_ping_next (left over from the last drained cycle) makes
        // `next < count` fail and the drain check silently drops the queue —
        // packet-heard repeaters would never get their TX check.
        _auto_ping_next = 0;
        _auto_ping_next_time = millis() + 500;  // start pinging after brief delay
      }
      break;
    }
  }
}

void UITask::onPathUpdated(const ContactInfo& contact, int16_t rssi, int8_t snr_x4) {
  if (!home) return;  // not yet initialized
  HomeScreen* hs = (HomeScreen*)home;

  // Cache path info for this contact
  HomeScreen::ContactCache* cc = hs->findOrCreateCache(contact.id.pub_key);
  cc->has_path_info = true;
  // out_path_len is the ENCODED path_len byte, not a hop count: decode hop count and
  // per-hop hash size, and copy the real byte length (hops * hash_size), clamped.
  uint8_t phs = 1;
  int hops = HomeScreen::decodeOutPathHops(contact.out_path_len, &phs);
  cc->path_hash_size = phs;
  if (hops <= 0) {
    cc->path_hops = 0;   // 0 = direct, -1 (unknown/flood) also shown as direct here
  } else {
    cc->path_hops = (uint8_t)hops;
    uint16_t total = (uint16_t)hops * phs;
    if (total > MAX_PATH_SIZE) total = MAX_PATH_SIZE;
    memcpy(cc->path, contact.out_path, total);
  }
  cc->rssi = rssi;
  cc->snr_x4 = snr_x4;

  if (!hs->_ct_path_pending) return;
  if (memcmp(contact.id.pub_key, hs->_ct_path_key, PUB_KEY_SIZE) != 0) return;
  hs->_ct_path_found = true;
}

void UITask::onTelemetryResponse(const ContactInfo& contact, float voltage, float temperature, float gps_lat, float gps_lon) {
  if (!home) return;
  HomeScreen* hs = (HomeScreen*)home;

  // Cache telemetry for this contact
  HomeScreen::ContactCache* cc = hs->findOrCreateCache(contact.id.pub_key);
  cc->has_telem = true;
  cc->voltage = voltage;
  cc->temperature = temperature;
  if (gps_lat != 0 || gps_lon != 0) {
    cc->has_gps = true;
    cc->gps_lat = gps_lat;
    cc->gps_lon = gps_lon;
  }

  if (!hs->_ct_telem_pending && !hs->_ct_gps_pending) return;
  if (hs->_ct_gps_pending) {
    hs->_ct_gps_pending = false;
    if (gps_lat != 0 || gps_lon != 0) {
      hs->_ct_gps_done = true;
    } else {
      hs->_ct_gps_no_fix = true;
    }
  }
  if (hs->_ct_telem_pending) {
    hs->_ct_telem_done = true;
    hs->_ct_telem_pending = false;
  }
}

void UITask::onStatusResponse(const ContactInfo& contact, uint32_t uptime_secs, uint16_t batt_mv) {
  if (!home) return;
  HomeScreen* hs = (HomeScreen*)home;

  // Cache status for this contact
  HomeScreen::ContactCache* cc = hs->findOrCreateCache(contact.id.pub_key);
  cc->has_status = true;
  cc->uptime_secs = uptime_secs;
  cc->batt_mv = batt_mv;

  if (!hs->_ct_status_pending) return;
  hs->_ct_status_done = true;
  hs->_ct_status_pending = false;
}

void UITask::onPingResponse(uint32_t latency_ms, float snr_there, float snr_back) {
  if (!home) return;
  HomeScreen* hs = (HomeScreen*)home;

  // Handle auto-ping response
  if (_auto_ping_pending) {
    _auto_ping_pending = false;
    // Find matching entry and fill TX data
    for (uint8_t i = 0; i < _signal_count; i++) {
      if (_signals[i].id == _auto_ping_current_id) {
        _signals[i].tx_snr_x4 = (int8_t)(snr_there * 4);
        _signals[i].has_tx = true;
        _signals[i].fail_count = 0;
        _signals[i].tx_count++;
        _signals[i].last_rtt_ms = latency_ms;
        // Update RX from ping reply (snr_back = how well we heard them)
        if (_signals[i].has_rx) {
          _signals[i].rx_snr_x4 = (int8_t)((_signals[i].rx_snr_x4 * 3 + (int8_t)(snr_back * 4)) / 4);
        } else {
          _signals[i].rx_snr_x4 = (int8_t)(snr_back * 4);
          _signals[i].has_rx = true;
        }
        _signals[i].rx_count++;
        _signals[i].last_heard = millis();
        break;
      }
    }
    _signal_time = millis();
    // Also update live RX with snr_back
    _last_rx_id = _auto_ping_current_id;
    _last_rx_snr_x4 = (int8_t)(snr_back * 4);
    _last_rx_time = millis();
    if (_manual_ping_id == _auto_ping_current_id) {
      char alert[32];
      snprintf(alert, sizeof(alert), "Ping %02X: %lums", _auto_ping_current_id, (unsigned long)latency_ms);
      showAlert(alert, 1200);
      _manual_ping_id = 0;
    }
    _auto_ping_next++;
    _auto_ping_next_time = millis() + 1000;
    return;
  }

  // Handle user-initiated ping
  if (!hs->_ct_ping_pending) return;
  hs->_ct_ping_done = true;
  hs->_ct_ping_pending = false;
  hs->_ct_ping_latency = latency_ms;
  hs->_ct_ping_snr_there = snr_there;
  hs->_ct_ping_snr_back = snr_back;

  // Update (or create) this repeater's entry with both TX+RX — don't wipe the
  // other tracked repeaters. We know the pinged contact's full pub_key, so store up to
  // 3 bytes: that keeps the entry unambiguous vs another repeater with the same 1st byte.
  uint8_t repeater_id = hs->_ct_path_key[0];
  int idx = -1;
  for (int i = 0; i < _signal_count; i++) {
    if (_signals[i].id == repeater_id) { idx = i; break; }
  }
  if (idx < 0) {
    if (_signal_count < SIGNAL_MAX) {
      idx = _signal_count++;
    } else {
      idx = 0;  // table full — evict oldest
      for (int i = 1; i < _signal_count; i++) {
        if (_signals[i].last_heard < _signals[idx].last_heard) idx = i;
      }
    }
    memset(&_signals[idx], 0, sizeof(_signals[idx]));
    setSignalHash(_signals[idx], hs->_ct_path_key, 3);
  } else if (_signals[idx].id_len < 3) {
    setSignalHash(_signals[idx], hs->_ct_path_key, 3);  // enrich a short/1-byte entry
  }
  rememberRepeaterHash(hs->_ct_path_key, 3);   // persist: acked ping confirms identity
  _signals[idx].tx_snr_x4 = (int8_t)(snr_there * 4);
  _signals[idx].has_tx = true;
  _signals[idx].tx_failed = false;
  _signals[idx].fail_count = 0;
  _signals[idx].tx_count++;
  _signals[idx].last_rtt_ms = latency_ms;
  _signals[idx].rx_snr_x4 = (int8_t)(snr_back * 4);
  _signals[idx].has_rx = true;
  _signals[idx].rx_count++;
  _signals[idx].last_heard = millis();
  _signal_time = millis();
  // Also update live RX
  _last_rx_id = repeater_id;
  _last_rx_snr_x4 = (int8_t)(snr_back * 4);
  _last_rx_time = millis();
}

void UITask::onDiscoverResponse(uint8_t node_type, int8_t snr_x4, int16_t rssi, uint8_t path_len, const uint8_t* pub_key, uint8_t pub_key_len) {
  if (!home) return;
  HomeScreen* hs = (HomeScreen*)home;

  // Signal probe mode: collect repeaters for auto-ping
  if (_probe_active && node_type == ADV_TYPE_REPEATER && pub_key_len >= 1) {
    uint8_t id = pub_key[0];
    // Discovery carries the repeater's full pub_key, so store up to 3 bytes (not the
    // path's hash size). That lets the signal entry be told apart from another repeater
    // sharing the same first byte — otherwise a 1-byte entry is ambiguous and unpingable.
    uint8_t dhsz = pub_key_len >= 3 ? 3 : (pub_key_len >= 1 ? pub_key_len : 1);
    rememberRepeaterHash(pub_key, dhsz);   // persist: discovery confirms identity
    // Find existing entry (keyed by first byte)
    int existing = -1;
    for (int i = 0; i < _signal_count; i++) {
      if (_signals[i].id == id) { existing = i; break; }
    }
    if (existing >= 0) {
      // Enrich the stored hash if discovery now gives us more bytes than before
      if (dhsz > _signals[existing].id_len) {
        setSignalHash(_signals[existing], pub_key, dhsz);
        // The richer hash may resolve an entry that couldn't be pinged before (the
        // whole point of an ambiguity probe) — queue a TX check right away instead
        // of waiting out the sweep backoff.
        if (!_signals[existing].has_tx && _auto_ping_queue_count < AUTO_PING_QUEUE_MAX) {
          _signals[existing].last_ping_time = 0;
          _auto_ping_queue[_auto_ping_queue_count++] = id;
        }
      }
    } else if (_signal_count < SIGNAL_MAX && _auto_ping_queue_count < AUTO_PING_QUEUE_MAX) {
      setSignalHash(_signals[_signal_count], pub_key, dhsz);
      _signals[_signal_count].rx_snr_x4 = snr_x4;
      _signals[_signal_count].has_rx = true;
      _signals[_signal_count].tx_snr_x4 = 0;
      _signals[_signal_count].has_tx = false;
      _signals[_signal_count].tx_failed = false;
      _signals[_signal_count].last_heard = millis();
      _signals[_signal_count].rx_count = 1;
      _signals[_signal_count].tx_count = 0;
      _signals[_signal_count].last_rtt_ms = 0;
      _signals[_signal_count].fail_count = 0;
      _signals[_signal_count].last_fail_time = 0;
      _signals[_signal_count].last_ping_time = 0;
      _signal_count++;
      _signal_time = millis();
      _auto_ping_queue[_auto_ping_queue_count++] = id;
    }
    // Fall through — NearbyScreen handler below won't trigger since _scan_active is false
  }

  if (!hs->_scan_active) return;

  // Check for duplicate by pub_key prefix (4 bytes)
  for (int i = 0; i < hs->_scan_count; i++) {
    if (hs->_scan_results[i].valid && pub_key_len >= 4 &&
        memcmp(hs->_scan_results[i].pub_key, pub_key, 4) == 0) {
      return;  // duplicate
    }
  }

  // Find empty slot
  if (hs->_scan_count >= SCAN_RESULT_SIZE) return;

  HomeScreen::ScanResult& sr = hs->_scan_results[hs->_scan_count];
  memset(&sr, 0, sizeof(sr));
  sr.valid = true;
  sr.node_type = node_type;
  sr.snr_x4 = snr_x4;
  sr.rssi = rssi;
  sr.path_len = path_len & 0x3F;  // decode hop count (top 2 bits of the raw byte = hash size)
  int copy_len = pub_key_len < PUB_KEY_SIZE ? pub_key_len : PUB_KEY_SIZE;
  memcpy(sr.pub_key, pub_key, copy_len);

  // Try to look up contact
  ContactInfo* ci = the_mesh.lookupContactByPubKey(pub_key, copy_len);
  if (ci) {
    strncpy(sr.name, ci->name, sizeof(sr.name) - 1);
    sr.name[sizeof(sr.name) - 1] = '\0';
    sr.in_contacts = true;
  } else {
    snprintf(sr.name, sizeof(sr.name), "<%02X> ???", pub_key[0]);
    sr.in_contacts = false;
  }

  hs->_scan_count++;
}

/*
  hardware-agnostic pre-shutdown activity should be done here
*/
void UITask::shutdown(bool restart){

  if (_known_dirty) {   // loop() saves this on a timer, so don't lose a recent change
    _known_dirty = false;
    saveKnownRepeaters(this);
  }

  #ifdef PIN_BUZZER
  /* note: we have a choice here -
     we can do a blocking buzzer.loop() with non-deterministic consequences
     or we can set a flag and delay the shutdown for a couple of seconds
     while a non-blocking buzzer.loop() plays out in UITask::loop()
  */
  buzzer.shutdown();
  uint32_t buzzer_timer = millis(); // fail-safe shutdown
  while (buzzer.isPlaying() && (millis() - 2500) < buzzer_timer)
    buzzer.loop();

  #endif // PIN_BUZZER

  if (restart) {
    _board->reboot();
  } else {
    // Power off board including radio, display, GPS and components
    _board->powerOff();
  }
}

bool UITask::isButtonPressed() const {
#ifdef PIN_USER_BTN
  return user_btn.isPressed();
#else
  return false;
#endif
}

void UITask::loop() {
#if defined(NRF52_PLATFORM)
  NRF_WDT->RR[0] = WDT_RR_RR_Reload;   // feed the watchdog (started in begin())
#endif
  sampleBattery();
  char c = 0;
#if UI_HAS_JOYSTICK
  int ev = user_btn.check();
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_ENTER);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_ENTER);  // REVISIT: could be mapped to different key code
  }
  ev = joystick_left.check();
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_LEFT);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_LEFT);
  }
  ev = joystick_right.check();
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_RIGHT);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_RIGHT);
  }
  ev = joystick_up.check();
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_UP);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_UP);
  }
  ev = joystick_down.check();
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_DOWN);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_DOWN);
  }
  ev = back_btn.check();
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_CANCEL);
  } else if (curr == compose && (ev == BUTTON_EVENT_DOUBLE_CLICK || ev == BUTTON_EVENT_TRIPLE_CLICK)) {
    // Back is backspace here: fast presses count one by one (the last is handled below)
    c = checkDisplayOn(KEY_CANCEL);
    for (int n = (ev == BUTTON_EVENT_TRIPLE_CLICK) ? 2 : 1; c != 0 && n > 0; n--) {
      curr->handleInput(c);
      if (curr != compose) c = 0;   // composer closed: drop the remaining presses
    }
  } else if (ev == BUTTON_EVENT_DOUBLE_CLICK) {
    checkDisplayOn(KEY_CANCEL);
    startSignalProbe(true);
    c = 0;
  } else if (ev == BUTTON_EVENT_TRIPLE_CLICK) {
    c = handleTripleClick(KEY_SELECT);
  }
#elif defined(PIN_USER_BTN)
  int ev = user_btn.check();
  if (ev == BUTTON_EVENT_CLICK) {
    c = checkDisplayOn(KEY_NEXT);
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    c = handleLongPress(KEY_ENTER);
  } else if (ev == BUTTON_EVENT_DOUBLE_CLICK) {
    c = handleDoubleClick(KEY_PREV);
  } else if (ev == BUTTON_EVENT_TRIPLE_CLICK) {
    c = handleTripleClick(KEY_SELECT);
  }
#endif
#if defined(UI_HAS_ROTARY_INPUT)
  RotaryInputEvent rotaryEv = rotary_input.poll();
  if (c == 0 && _display != NULL && _display->isOn()) {
    if (rotaryEv == RotaryInputEvent::Next) {
      c = KEY_NEXT;
    } else if (rotaryEv == RotaryInputEvent::Prev) {
      c = KEY_PREV;
    }
  }
#endif
#if defined(PIN_USER_BTN_ANA)
  if (abs(millis() - _analogue_pin_read_millis) > 10) {
    int ev = analog_btn.check();
    if (ev == BUTTON_EVENT_CLICK) {
      c = checkDisplayOn(KEY_NEXT);
    } else if (ev == BUTTON_EVENT_LONG_PRESS) {
      c = handleLongPress(KEY_ENTER);
    } else if (ev == BUTTON_EVENT_DOUBLE_CLICK) {
      c = handleDoubleClick(KEY_PREV);
    } else if (ev == BUTTON_EVENT_TRIPLE_CLICK) {
      c = handleTripleClick(KEY_SELECT);
    }
    _analogue_pin_read_millis = millis();
  }
#endif
#if defined(BACKLIGHT_BTN)
  if (millis() > next_backlight_btn_check) {
    bool touch_state = digitalRead(PIN_BUTTON2);
#if defined(DISP_BACKLIGHT)
    digitalWrite(DISP_BACKLIGHT, !touch_state);
#elif defined(EXP_PIN_BACKLIGHT)
    expander.digitalWrite(EXP_PIN_BACKLIGHT, !touch_state);
#endif
    next_backlight_btn_check = millis() + 300;
  }
#endif

  if (c != 0 && curr) {
    curr->handleInput(c);
    extendAutoOff();   // extend auto-off timer
    _next_refresh = 100;  // trigger refresh
  }

  userLedHandler();

  // Process auto-ping queue
  if (_auto_ping_queue_count > 0 && !_auto_ping_pending &&
      _auto_ping_next < _auto_ping_queue_count &&
      millis() >= _auto_ping_next_time) {
    HomeScreen* hs = home ? (HomeScreen*)home : nullptr;
    bool user_ping_active = hs && hs->_ct_ping_pending;

    if (!user_ping_active) {
      uint8_t hash = _auto_ping_queue[_auto_ping_next];
      // Resolve the queued 1-byte id to its signal entry, then look the contact up by
      // the FULL captured hash (id_hash/id_len). A bare 1-byte prefix can resolve to the
      // wrong same-prefix contact (e.g. two repeaters both starting 0xAB), so require a
      // UNIQUE match — if the prefix is ambiguous or unknown, don't ping a guessed node.
      const uint8_t* key = &hash;
      uint8_t klen = 1;
      for (uint8_t i = 0; i < _signal_count; i++) {
        if (_signals[i].id == hash) {
          if (_signals[i].id_len >= 1) { key = _signals[i].id_hash; klen = _signals[i].id_len; }
          break;
        }
      }
      ContactInfo ci;
      int matches = the_mesh.lookupUniqueContact(key, klen, ci);
      if (matches == 1) {
        uint32_t est_timeout;
        int result = the_mesh.sendPing(ci, est_timeout);
        if (result != MSG_SEND_FAILED) {
          _auto_ping_pending = true;
          _auto_ping_current_id = hash;
          _auto_ping_timeout = millis() + est_timeout + 2000;
          // Record ping time on the signal entry, and adopt the resolved contact's
          // pub_key prefix (3 bytes) — the entry then stays unambiguous even after
          // it's pruned and recreated from a 1-byte path hop.
          for (uint8_t i = 0; i < _signal_count; i++) {
            if (_signals[i].id == hash) {
              _signals[i].last_ping_time = millis();
              if (_signals[i].id_len < 3) setSignalHash(_signals[i], ci.id.pub_key, 3);
              break;
            }
          }
          rememberRepeaterHash(ci.id.pub_key, 3);   // persist the resolved identity
        } else {
          // Send failed — mark tx_failed on signal entry
          for (uint8_t i = 0; i < _signal_count; i++) {
            if (_signals[i].id == hash) {
              _signals[i].tx_failed = true;
              _signals[i].fail_count++;
              _signals[i].last_fail_time = millis();
              break;
            }
          }
          if (_manual_ping_id == hash) {
            showAlert("Ping: FAILED", 1200);
            _manual_ping_id = 0;
          }
          _auto_ping_next++;
          _auto_ping_next_time = millis() + 1000;
        }
      } else {
        // No unique contact for this hash — either unknown, or an ambiguous same-prefix
        // ID we can't safely disambiguate. No ping was actually sent, so this is NOT a
        // TX failure: leave TX as "?" (don't set tx_failed / bump the fail backoff, or
        // reachable repeaters converge to a permanent "X"). Stamp last_ping_time so the
        // sweep doesn't re-queue it tightly, and for ambiguous ids schedule a quiet
        // discovery probe — discovery carries the full pub_key, so the enriched entry
        // resolves on the next cycle.
        for (uint8_t i = 0; i < _signal_count; i++) {
          if (_signals[i].id == hash) {
            _signals[i].last_ping_time = millis();
            break;
          }
        }
        if (matches >= 2) _pending_auto_probe = true;
        if (_manual_ping_id == hash) {
          if (matches >= 2) { showAlert("Resolving repeater...", 1200); }
          else              { showAlert("Ping: no contact", 1200); }
          _manual_ping_id = 0;
        }
        _auto_ping_next++;
        _auto_ping_next_time = millis() + 500;
      }
    }
  }

  // Auto-ping timeout — mark tx_failed on signal entry
  if (_auto_ping_pending && millis() > _auto_ping_timeout) {
    for (uint8_t i = 0; i < _signal_count; i++) {
      if (_signals[i].id == _auto_ping_current_id) {
        _signals[i].tx_failed = true;
        _signals[i].fail_count++;
        _signals[i].last_fail_time = millis();
        break;
      }
    }
    if (_manual_ping_id == _auto_ping_current_id) {
      char alert[24];
      snprintf(alert, sizeof(alert), "Ping %02X: FAILED", _auto_ping_current_id);
      showAlert(alert, 1200);
      _manual_ping_id = 0;
    }
    _auto_ping_pending = false;
    _auto_ping_next++;
    _auto_ping_next_time = millis() + 1000;
  }

  // Auto-ping queue fully drained — reset so probe can re-trigger
  if (_auto_ping_queue_count > 0 && _auto_ping_next >= _auto_ping_queue_count && !_auto_ping_pending) {
    _auto_ping_queue_count = 0;
  }

  // An auto-ping hit an ambiguous short hash — run a quiet discovery probe once the
  // queue is idle so the entry gets enriched with more hash bytes (full pub_key) and
  // the next ping cycle can resolve it to a unique contact. Rate-limited to one
  // probe per 2 min so an unresolvable entry can't spam discovery scans.
  if (_pending_auto_probe && _auto_ping_queue_count == 0 && !_auto_ping_pending &&
      !_probe_active && millis() >= _next_auto_probe_time) {
    _pending_auto_probe = false;
    _next_auto_probe_time = millis() + 120000UL;
    startSignalProbe(false);
  }

  // Speed-adaptive timing divisor
  unsigned int td = 1;
#if ENV_INCLUDE_GPS == 1
  if (_motion_mode == 2) { td = 2; }        // Bike: always active
  else if (_motion_mode == 3) { td = 4; }   // Drive: always active
  else if (_motion_mode == 1) {              // Auto: speed-based with hysteresis
    LocationProvider* nmea = _sensors->getLocationProvider();
    if (nmea != NULL && nmea->isValid()) {
      float speed_mph = nmea->getSpeed() / 1000.0f * 1.15078f;
      // Hysteresis: upshift at 5/25 mph, downshift at 3/20 mph
      // _td holds previous tier so GPS jitter near thresholds won't cause toggling
      if (_td >= 4) {        // currently drive
        td = (speed_mph < 20.0f) ? ((speed_mph >= 3.0f) ? 2 : 1) : 4;
      } else if (_td >= 2) { // currently bike
        td = (speed_mph >= 25.0f) ? 4 : ((speed_mph < 3.0f) ? 1 : 2);
      } else {               // currently walk
        td = (speed_mph >= 25.0f) ? 4 : ((speed_mph >= 5.0f) ? 2 : 1);
      }
    }
  }
#endif
  _td = td;  // GPS-derived tier (kept pure so the hysteresis above stays stable)
  // Phone motion hint (companion app) boosts ping cadence when the radio's GPS is off/idle
  { uint8_t pd = phoneMotionDivisor(); if (pd > td) td = pd; }

  // Prune signal entries not heard within 5 min (scaled by motion). Done here — not
  // in the status-bar render — so the Signals table can't go stale while the display
  // is off/asleep or the signal bars are hidden.
  pruneStaleSignals(300000UL / td);

  // ----- Repeater watch: alert when a watched repeater degrades or recovers -----
  static unsigned long next_watch_check = 0;
  if (millis() >= next_watch_check) {
    next_watch_check = millis() + 2000;
    unsigned long silent_ms = 300000UL / td;  // same threshold that would have pruned it
    for (int k = 0; k < KNOWN_RPT_MAX; k++) {
      auto& kr = _known_rpts[k];
      if (kr.len == 0 || !kr.watched) continue;
      // Locate the live signal entry for this watched hash
      int si = -1;
      for (int s = 0; s < _signal_count; s++) {
        if (_signals[s].id == kr.hash[0]) { si = s; break; }
      }
      uint8_t new_state;
      if (si < 0 || millis() - _signals[si].last_heard > silent_ms) {
        new_state = 3;                                  // silent: not hearing it at all
      } else if (_signals[si].tx_failed) {
        new_state = 2;                                  // heard, but pings failing
      } else if (_signals[si].has_tx) {
        new_state = 1;                                  // bidirectional OK
      } else {
        new_state = kr.watch_state;                     // indeterminate ("?"), keep last
      }
      if (new_state != kr.watch_state) {
        bool was_bad = (kr.watch_state == 2 || kr.watch_state == 3);
        bool is_bad = (new_state == 2 || new_state == 3);
        bool announce = false;
        if (kr.watch_state != 0 && is_bad && !was_bad &&
            (kr.last_alert == 0 || millis() - kr.last_alert > 60000UL)) {
          announce = true;   // degraded (rate-limited)
        } else if (was_bad && !is_bad && kr.last_alert != 0) {
          announce = true;   // recovered — only after we actually alerted the loss
        }
        kr.watch_state = new_state;
        if (announce) {
          kr.last_alert = millis();
          // Resolve a display name (unique contact match), else hex
          char nbuf[20];
          ContactInfo wci;
          if (the_mesh.lookupUniqueContact(kr.hash, kr.len, wci) == 1) {
            strncpy(nbuf, wci.name, sizeof(nbuf) - 1);
            nbuf[sizeof(nbuf) - 1] = '\0';
          } else {
            int p = 0;
            for (uint8_t b = 0; b < kr.len && p + 2 < (int)sizeof(nbuf); b++)
              p += snprintf(nbuf + p, sizeof(nbuf) - p, "%02X", kr.hash[b]);
          }
          char alert[40];
          if (new_state == 3)      snprintf(alert, sizeof(alert), "Watch: %s SILENT", nbuf);
          else if (new_state == 2) snprintf(alert, sizeof(alert), "Watch: %s TX FAIL", nbuf);
          else                     snprintf(alert, sizeof(alert), "Watch: %s OK", nbuf);
          if (_display != NULL && !_display->isOn()) _display->turnOn();
          if (_display != NULL && _display->isOn()) {
            extendAutoOff();
            _next_refresh = 100;
          }
          showAlert(alert, 2500);
#ifdef PIN_BUZZER
          if (is_bad) buzzer.play("watch:d=8,o=6,b=180:c7,p,c7,p,c7");
          else        buzzer.play("watchok:d=16,o=6,b=160:c,e,g");
#endif
#ifdef PIN_VIBRATION
          if (is_bad) vibration.trigger();
#endif
        }
      }
    }
  }

  // Persist the known-repeater cache when it changed (throttled to spare flash)
  static unsigned long next_known_save = 0;
  if (_known_dirty && millis() >= next_known_save) {
    _known_dirty = false;
    next_known_save = millis() + 30000;
    saveKnownRepeaters(this);
  }

  // Adaptive signal refresh (sweep every 30s when idle, auto_tx_enabled)
  // Best repeater: adaptive backoff (30s/60s/120s based on check count)
  // Others: fixed 120s interval or retry on tx_failed
  if (_auto_tx_enabled && _auto_ping_queue_count == 0 && !_auto_ping_pending && !_probe_active &&
      _signal_count > 0 && millis() >= _retry_ping_time) {
    _retry_ping_time = millis() + 60000UL / td;

    // Find best repeater (shared scorer — matches the status-bar highlight + app)
    int best = pickBestSignal();
    if (best < 0) best = 0;

    // Track best repeater changes — reset backoff when best changes
    if (_signals[best].id != _best_ping_id) {
      _best_ping_id = _signals[best].id;
      _best_ping_count = 0;
    }

    // Adaptive interval for best: 60s (checks 0-3), 120s (4-7), 300s (8+)
    unsigned long best_interval = _best_ping_count < 4 ? 60000UL / td : _best_ping_count < 8 ? 120000UL / td : 300000UL / td;
    // Backoff interval for failed pings: 60s, 120s, then a slow 300s lane — never stop
    // outright: we only keep entries we're actively hearing (RX), and a repeater we can
    // hear is worth re-checking (a permanent "X" would otherwise never clear).
    unsigned long fail_interval = _signals[best].fail_count < 2 ? 60000UL / td :
                                  _signals[best].fail_count < 4 ? 120000UL / td : 300000UL / td;
    unsigned long best_age = millis() - _signals[best].last_heard;
    unsigned long tx_age = _signals[best].last_ping_time > 0 ? millis() - _signals[best].last_ping_time : 999999UL;
    if (best_age < 300000UL / td) {
      bool retry_failed = _signals[best].tx_failed && fail_interval > 0 &&
                          (millis() - _signals[best].last_fail_time > fail_interval);
      bool refresh_stale = tx_age > best_interval && _signals[best].has_tx;
      // tx_age guard: an unresolvable (ambiguous/unknown) entry stamps last_ping_time
      // without setting tx_failed, so don't re-queue it on every sweep
      bool never_checked = !_signals[best].has_tx && !_signals[best].tx_failed &&
                           tx_age > 60000UL / td;
      if (retry_failed || refresh_stale || never_checked) {
        _signals[best].tx_failed = false;
        _signals[best].has_tx = false;
        _auto_ping_queue[_auto_ping_queue_count++] = _signals[best].id;
        _best_ping_count++;
      }
    }

    // Fill remaining slots with other stale (>120s) or failed entries
    for (uint8_t i = 0; i < _signal_count && _auto_ping_queue_count < AUTO_PING_QUEUE_MAX; i++) {
      if (i == best) continue;
      unsigned long age = millis() - _signals[i].last_heard;
      if (age >= 300000UL / td) continue;  // too old, will be pruned
      unsigned long fi = _signals[i].fail_count < 2 ? 60000UL / td :
                         _signals[i].fail_count < 4 ? 120000UL / td : 300000UL / td;
      bool retry_failed = _signals[i].tx_failed && fi > 0 &&
                          (millis() - _signals[i].last_fail_time > fi);
      unsigned long txa = _signals[i].last_ping_time > 0 ? millis() - _signals[i].last_ping_time : 999999UL;
      bool refresh_stale = txa > 120000UL / td && _signals[i].has_tx;
      // txa guard: unresolvable entries stamp last_ping_time without tx_failed —
      // back off instead of re-queueing them on every sweep
      bool never_checked = !_signals[i].has_tx && !_signals[i].tx_failed &&
                           txa > 120000UL / td;
      if (retry_failed || refresh_stale || never_checked) {
        _signals[i].tx_failed = false;
        _signals[i].has_tx = false;
        _auto_ping_queue[_auto_ping_queue_count++] = _signals[i].id;
      }
    }

    if (_auto_ping_queue_count > 0) {
      _auto_ping_next = 0;
      _auto_ping_next_time = millis() + 500;
    }
  }

  // Signal probe completion: discovery scan finished
  if (_probe_active && millis() > _probe_timeout) {
    _probe_active = false;
    if (_auto_tx_enabled && _signal_count > 0) {
      _auto_ping_next = 0;
      _auto_ping_next_time = millis() + 500;
    } else if (_signal_count == 0) {
      showAlert("No repeaters found", 1500);
    }
  }

  // Companion-app explicit signal-probe request (circle-arrow refresh in the app)
  if (_ext_probe_request) {
    _ext_probe_request = false;
    if (!_probe_active && !_auto_ping_pending) startSignalProbe(true);
  }

  // Auto-trigger signal probe when signal data goes stale (5 min)
  if (_auto_tx_enabled && !_probe_active && !_probe_done && _auto_ping_queue_count == 0 &&
      _last_rx_time > 0 && !_auto_ping_pending) {
    unsigned long now = millis();
    if ((now - _signal_time > 300000UL / td) && (now - _last_rx_time > 300000UL / td)) {
      startSignalProbe(false);
    }
  }

  // Periodic discovery while in motion mode (find new repeaters entering range)
#if ENV_INCLUDE_GPS == 1
  if (_motion_mode > 0 && _auto_tx_enabled && !_probe_active && !_auto_ping_pending &&
      _auto_ping_queue_count == 0 && millis() >= _discovery_sweep_time) {
    startSignalProbe(false);
    _discovery_sweep_time = millis() + 120000UL / td;
  }
#endif

#ifdef PIN_BUZZER
  if (buzzer.isQuiet() != (bool)_node_prefs->buzzer_quiet) buzzer.quiet(_node_prefs->buzzer_quiet);  // changed by CLI
  if (buzzer.isPlaying())  buzzer.loop();
#endif

#if MESHWX_WEATHER
  _wx.loop();
  {
    char wxbuf[32];
    uint8_t level;
    if (_wx.takeAlert(wxbuf, sizeof(wxbuf), level)) {
      // A warning (or watch) now covers us: wake up, and open the alert list if
      // nobody was looking at the screen.
      bool was_off = _display != NULL && !_display->isOn();
      if (_display != NULL) {
        if (!_display->isOn()) _display->turnOn();
        extendAutoOff();
        _next_refresh = 100;
      }
      if (was_off) gotoWeatherAlerts();
      showAlert(wxbuf, 4000);
#ifdef PIN_BUZZER
      if (level >= 2) buzzer.play("wxwarn:d=8,o=6,b=200:c7,p,c7,p,c7,p,c7");
      else            buzzer.play("wxwatch:d=8,o=6,b=160:e,p,e");
#endif
#ifdef PIN_VIBRATION
      vibration.trigger();
#endif
    }
    // the request result waits until an alert popup (e.g. a warning it brought) is gone
    if (millis() >= _alert_expiry && _wx.takeResult(wxbuf, sizeof(wxbuf))) showAlert(wxbuf, 1500);
    if (_wx.revision() != _wx_seen_rev) {
      _wx_seen_rev = _wx.revision();
      if (_display != NULL && _display->isOn()) _next_refresh = 100;
    }
  }
#endif

  if (curr) curr->poll();

  if (_display != NULL && _display->isOn()) {
    if (millis() >= _next_refresh && curr) {
      _display->startFrame();
      int delay_millis = curr->render(*_display);
      if (millis() < _alert_expiry) {  // render alert popup
        _display->setTextSize(1);
        int y = _display->height() / 3;
        int p = _display->height() / 32;
        _display->setColor(UIColor::popup_bkg);
        _display->fillRect(p, y, _display->width() - p*2, y);
        _display->setColor(UIColor::popup_txt);  // draw box border
        _display->drawRect(p, y, _display->width() - p*2, y);
        _display->drawTextCentered(_display->width() / 2, y + p*3, _alert);
        _next_refresh = _alert_expiry;   // will need refresh when alert is dismissed
      } else {
        _next_refresh = millis() + delay_millis;
      }
      _display->endFrame();
    }
#ifdef KEEP_DISPLAY_ON_USB
    // Opt-in: refresh the auto-off deadline while externally powered, so the
    // timer counts from the moment external power is removed. Off by default
    // because OLED panels burn in quickly; only enable for LCD targets or
    // where the display is replaceable.
    if (board.isExternalPowered()) {
      extendAutoOff();
    }
#endif
    if (_node_prefs->ui_auto_off_delay > 0 && millis() > _auto_off) {   // 0 = stay on
      _display->turnOff();
    }
  }

#ifdef PIN_VIBRATION
  vibration.loop();
#endif

#ifdef AUTO_SHUTDOWN_MILLIVOLTS
  if (millis() > next_batt_chck) {
    uint16_t milliVolts = getBattMilliVolts();
    if (milliVolts > 0 && milliVolts < AUTO_SHUTDOWN_MILLIVOLTS) {
      if(!board.isExternalPowered()) {
        if (_display != NULL) {
          _display->startFrame();
          _display->setTextSize(2);
          _display->setColor(UIColor::warning_txt);
          _display->drawTextCentered(_display->width() / 2, 20, "Low Battery.");
          _display->drawTextCentered(_display->width() / 2, 40, "Shutting Down!");
          _display->endFrame();
          if (_display->isEink() == false) { delay(3000); }
        }
        shutdown();
      }
    }
    next_batt_chck = millis() + 8000;
  }
#endif
}

char UITask::checkDisplayOn(char c) {
  if (_display != NULL) {
    if (!_display->isOn()) {
      _display->turnOn();   // turn display on and consume event
      c = 0;
    }
    extendAutoOff();   // extend auto-off timer
    _next_refresh = 0;  // trigger refresh
  }
  return c;
}

char UITask::handleLongPress(char c) {
  if (millis() - ui_started_at < 8000) {   // long press in first 8 seconds since startup -> CLI/rescue
    the_mesh.enterCLIRescue();
    c = 0;   // consume event
  } else {
    c = checkDisplayOn(c);   // if display is off, only wake it, same as a click
  }
  return c;
}

char UITask::handleDoubleClick(char c) {
  MESH_DEBUG_PRINTLN("UITask: double-click triggered");
  checkDisplayOn(c);
  return c;
}

void UITask::startSignalProbe(bool manual) {
  if (_probe_active) return;  // already probing

  HomeScreen* hs = home ? (HomeScreen*)home : nullptr;
  if (!hs) return;

  // Don't interfere with NearbyScreen scan, active pings, or user composing
  if (hs->_scan_active) return;
  if (_auto_ping_queue_count > 0) return;
  if (_auto_ping_pending) return;
  if (hs->_ct_ping_pending) return;
  if (curr == compose || curr == contact_select || curr == channel_select) return;

  // Start discovery scan
  _probe_scan_tag = random(1, 0x7FFFFFFF);
  the_mesh.startDiscoveryScan(_probe_scan_tag);
  _probe_active = true;
  _probe_timeout = millis() + 8000;
  _probe_done = true;

  // Cancel in-flight pings (don't wipe signal entries — new discoveries merge in)
  _auto_ping_queue_count = 0;
  _auto_ping_next = 0;
  _auto_ping_pending = false;

  if (manual) {
    showAlert("Signal probe...", 2000);
  }
}

char UITask::handleTripleClick(char c) {
  MESH_DEBUG_PRINTLN("UITask: triple click triggered");
  checkDisplayOn(c);
  toggleBuzzer();
  c = 0;
  return c;
}

bool UITask::getGPSState() {
  if (_sensors != NULL) {
    int num = _sensors->getNumSettings();
    for (int i = 0; i < num; i++) {
      if (strcmp(_sensors->getSettingName(i), "gps") == 0) {
        return !strcmp(_sensors->getSettingValue(i), "1");
      }
    }
  }
  return false;
}

void UITask::extendAutoOff() {
  _auto_off = millis() + _node_prefs->ui_auto_off_delay * 1000;
}

void UITask::toggleGPS() {
    if (_sensors != NULL) {
    // toggle GPS on/off
    int num = _sensors->getNumSettings();
    for (int i = 0; i < num; i++) {
      if (strcmp(_sensors->getSettingName(i), "gps") == 0) {
        if (strcmp(_sensors->getSettingValue(i), "1") == 0) {
          _node_prefs->getGpsPrefs()->setGpsEnabled(*_sensors, false);
          notify(UIEventType::ack);
        } else {
          _node_prefs->getGpsPrefs()->setGpsEnabled(*_sensors, true);
          notify(UIEventType::ack);
        }
        the_mesh.savePrefs();
        showAlert(_node_prefs->gps_enabled ? "GPS: Enabled" : "GPS: Disabled", 800);
        _next_refresh = 0;
        break;
      }
    }
  }
}

// Take one fix now, without changing the GPS setting ("set ui.gps_action once")
void UITask::triggerGPS() {
  LocationProvider* location = _sensors != NULL ? _sensors->getLocationProvider() : NULL;
  if (location != NULL && !(location->hasHardwareEnableState() && !location->isHardwareEnabled())
      && location->startOnce()) {
    notify(UIEventType::ack);
  }
  _next_refresh = 0;
}

void UITask::toggleBuzzer() {
    // Toggle buzzer quiet mode
  #ifdef PIN_BUZZER
    if (buzzer.isQuiet()) {
      buzzer.quiet(false);
      notify(UIEventType::ack);
    } else {
      buzzer.quiet(true);
    }
    _node_prefs->buzzer_quiet = buzzer.isQuiet();
    the_mesh.savePrefs();
    showAlert(buzzer.isQuiet() ? "Buzzer: OFF" : "Buzzer: ON", 800);
    _next_refresh = 0;  // trigger refresh
  #endif
}
