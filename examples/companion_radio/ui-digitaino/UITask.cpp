#include "UITask.h"
#include <math.h>
#include <helpers/TxtDataHelpers.h>
#include <helpers/AdvertDataHelpers.h>
#include <RTClib.h>
#include "../MyMesh.h"
#include "target.h"
#include "Dashboard.h"
#include "LocationUI.h"
#include "MenuTree.h"
#include "MessagesUI.h"
#include "NodesUI.h"
#include "QuickReplies.h"
#include "RadioUI.h"
#include "SettingsUI.h"

#if !UI_HAS_JOYSTICK
  #error "ui-digitaino needs a joystick (UI_HAS_JOYSTICK=1): its screens ignore NEXT/PREV/SELECT"
#endif

#define BOOT_SCREEN_MILLIS   3000   // 3 seconds

#ifdef PIN_STATUS_LED
#define LED_ON_MILLIS     20
#define LED_ON_MSG_MILLIS 200
#define LED_CYCLE_MILLIS  4000
#endif

#define LONG_PRESS_MILLIS   1200
#define RESCUE_WINDOW_MILLIS  8000   // after startup, a long press on the joystick enters CLI rescue
#define ENTER_GUARD_MILLIS     350   // after a screen change, so a double-tap can't act on the new screen
#define KEY_REPEAT_DELAY_MILLIS  600   // holding a direction, see repeatDirection()
#define KEY_REPEAT_MILLIS        150
#define TOP_BAR_H           14   // height of always-visible top bar

#ifndef UI_RECENT_LIST_SIZE
  #define UI_RECENT_LIST_SIZE 4
#endif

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
      _task->gotoDashboard();
    }
  }
};

// The pages opened from the dashboard and the menu. They all live in this one class until
// each gets its own screen.
class HomeScreen : public UIScreen {
  friend class UITask;
  friend class DashboardScreen;
  friend class MenuScreen;
  enum HomePage {
#if MESHWX_WEATHER
    WEATHER,
#endif
#if UI_SENSORS_PAGE == 1
    SENSORS,
#endif
  };

  UITask* _task;
  mesh::RTCClock* _rtc;
  SensorManager* _sensors;
  NodePrefs* _node_prefs;
  uint8_t _page;
  int32_t tzSecs() const { return timeZoneSeconds(_node_prefs->tz_offset); }
  bool _needs_fast_refresh; // true when any visible age < 60s
  bool _page_active;               // cleared by a page to close itself, see handleInput()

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

  static bool clockIsSet(uint32_t now) { return now > CLOCK_SET_AFTER; }

  // "Tue 23 Dec", or an empty string while the clock is not set
  void formatDate(char* buf, size_t len) const {
    static const char* const days[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    static const char* const months[] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    uint32_t now = _rtc->getCurrentTime();
    buf[0] = 0;
    if (!clockIsSet(now)) return;
    DateTime dt(now + tzSecs());
    snprintf(buf, len, "%s %d %s", days[dt.dayOfTheWeek()], dt.day(), months[dt.month() - 1]);
  }

  // Repeaters not heard for this long are dropped; sooner while moving
  unsigned long signalPruneMs() const {
    unsigned int td = 1;
#if ENV_INCLUDE_GPS == 1
    if (_task->_motion_mode == 2) { td = 2; }
    else if (_task->_motion_mode == 3) { td = 4; }
    else if (_task->_motion_mode == 1) {
      LocationProvider* nmea = sensors.getLocationProvider();
      if (nmea != NULL && nmea->isValid()) {
        float speed_mph = speedMph(nmea);
        if (speed_mph >= 25.0f) td = 4;
        else if (speed_mph >= 5.0f) td = 2;
      }
    }
#endif
    // Phone motion hint boosts pruning cadence even when the radio's GPS is off
    { uint8_t pd = _task->phoneMotionDivisor(); if (pd > td) td = pd; }
    return 300000UL / td;
  }

#if ENV_INCLUDE_GPS == 1
  static float speedMph(LocationProvider* nmea) { return mphFromMilliknots(nmea->getSpeed()); }
  static const char* headingText(LocationProvider* nmea) {
    static const char* const dirs[] = {"N","NE","E","SE","S","SW","W","NW"};
    int di = ((int)(nmea->getCourse() / 1000.0f + 22.5f) % 360) / 45;
    if (di < 0) di = 0;
    if (di > 7) di = 7;
    return dirs[di];
  }
#endif

  // Renders vertical battery icon (5px wide x 12px tall) at right_edge.
  // Returns new right_x (left edge of battery area) for further right-zone packing.
  int renderVerticalBattery(DisplayDriver& display, int right_edge, uint16_t batteryMilliVolts) {
    if (readUiFlags(_node_prefs->ui_flags).bar_voltage) {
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

  // flags: StatusBarFlags
  void renderStatusBar(DisplayDriver& display, uint8_t flags) {
    display.setColor(UIColor::primary_txt);
    display.setTextSize(1);

    // === RIGHT ZONE (packed from right edge) ===
    int right_x = display.width();

    // 1. Vertical battery
    right_x = renderVerticalBattery(display, right_x, _task->getBattMilliVoltsAvg());

    // 2. Mute icon (8x8, shown when buzzer is quiet)
#ifdef PIN_BUZZER
    if (_task->isBuzzerQuiet()) {
      right_x -= 8;
      display.setColor(UIColor::warning_txt);
      display.drawXbm(right_x, 3, muted_icon, 8, 8);
      right_x -= 2;
    }
#endif

    // 3. Signal bars (when enabled)
    bool show_signal = readUiFlags(_node_prefs->ui_flags).bar_signal;
    // Unified layout: AA ▼[BARS] ▲[BARS] [mute][bat]
    // Draw order (right-to-left): TX bars, RX bars, hex ID
    if (show_signal && (flags & STATUS_NOISE_FLOOR)) {
      // As wide as ID, RX and TX together, so that the rest of the bar stays where it is
      const int slot_w = 12 + 2 + 11 + 1 + 11;
      int floor_dbm = radio_driver.getNoiseFloor();
      char nf[7];
      if (floor_dbm < 0) snprintf(nf, sizeof(nf), "NF%d", floor_dbm);
      else strcpy(nf, "NF ?");   // not measured yet
      display.setColor(UIColor::secondary_txt);
      display.setCursor(right_x - (int)strlen(nf) * 6, 3);
      display.print(nf);
      right_x -= slot_w + 1;
    } else if (show_signal) {
      int bars_w = 11;
      int bars_y = 3;

      // Blink arrows on recent activity (300ms on/off)
      bool rx_recent = _task->_last_rx_time > 0 && (millis() - _task->_last_rx_time) < 600;
      bool tx_recent = _task->_last_tx_time > 0 && (millis() - _task->_last_tx_time) < 600;
      bool blink_phase = (millis() / 150) & 1;  // toggles every 150ms
      bool rx_blink_on = rx_recent ? blink_phase : true;
      bool tx_blink_on = tx_recent ? blink_phase : true;
      if (rx_recent || tx_recent) _needs_fast_refresh = true;

      unsigned long prune_ms = signalPruneMs();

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
          int tx_bars = uikit::snrToBars(entry.tx_snr_x4);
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
        int rx_bars = uikit::snrToBars(entry.rx_snr_x4);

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
        int rx_bars = uikit::snrToBars(_task->_last_rx_snr_x4);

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

      right_x -= 1;
    }

    // === LEFT ZONE (packed from left edge) ===
    int left_x = 0;
    int left_max = right_x - 2;

    // 1. HH:MM clock
    {
      uint32_t now = _rtc->getCurrentTime();
      if (clockIsSet(now)) {
        uint32_t t = now + tzSecs();
        int mins = (t / 60) % 60;
        int hours = (t / 3600) % 24;
        char clk[6];
        snprintf(clk, sizeof(clk), "%02d:%02d", hours, mins);
        display.setColor(UIColor::primary_txt);
        display.setCursor(left_x, 3);
        display.print(clk);
        left_x += 5 * 6;  // 5 chars * 6px
      }
    }

    // 2. GPS indicator (satellite icon + sat count, or off icon when disabled)
#if ENV_INCLUDE_GPS == 1
    if (!(flags & STATUS_NO_GPS)) {
      bool gps_on = _task->getGPSState();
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
    }
#endif

    // 3. Envelope (always shown — unread: filled + count, read: open outline)
    {
      int msg_count = _task->getMsgCount();
      if (left_x > 0) left_x += 2;
      if (left_x + 7 <= left_max) {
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
    if (readUiFlags(_node_prefs->ui_flags).bar_speed && !(flags & STATUS_NO_SPEED)) {
      LocationProvider* nmea = sensors.getLocationProvider();
      if (nmea != NULL && nmea->isValid()) {
        float speed_mph = speedMph(nmea);
        if (isMoving(speed_mph)) {
          char spd[14];
          snprintf(spd, sizeof(spd), "%.0f%s", speed_mph, headingText(nmea));
          int sw = (int)strlen(spd) * 6;
          if (left_x > 0) left_x += 2;
          if (left_x + sw <= left_max) {
            display.setColor(UIColor::primary_txt);
            display.setCursor(left_x, 3);
            display.print(spd);
            left_x += sw;
          }
        }
      }
    }
#endif
  }

  // The status bar as it is drawn above every page and the menu. Returns true while something
  // in it is animated.
  bool drawTopBar(DisplayDriver& display, uint8_t flags = 0) {
    display.setColor(UIColor::title_bkg);
    display.fillRect(0, 0, display.width(), 12);
    _needs_fast_refresh = false;
    display.setTextSize(1);
    display.setColor(UIColor::primary_txt);
    renderStatusBar(display, flags);
    return _needs_fast_refresh;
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

  // The dashboard's weather panel: the weather here (else the forecast), and an alert covering us
  void wxFillDash(DashModel& m) {
    MeshWXClient& wx = _task->_wx;
    const size_t n = sizeof(m.weather[0]);
    m.weather_available = true;

    const MeshWXClient::ObsState& o = wx.obs();
    const MeshWXClient::ForecastState& f = wx.forecast();
    if (o.valid) {
      const meshwx::ObsStation& st = o.st;
      if (st.temp_f != meshwx::TEMP_UNKNOWN) snprintf(m.weather[0], n, "%d\xF8 %s", st.temp_f, meshwx::skyShort(st.sky));
      else snprintf(m.weather[0], n, "%s", meshwx::skyShort(st.sky));

      const char* dir = meshwx::compassLabel(st.wind_dir);
      if (st.wind_mph == 0) strcpy(m.weather[1], "Calm");
      else if (st.wind_mph == meshwx::U8_UNKNOWN) m.weather[1][0] = 0;
      else if (st.gust_mph) snprintf(m.weather[1], n, "%s%ug%u", dir, st.wind_mph, st.gust_mph);
      else snprintf(m.weather[1], n, "%s %umph", dir, st.wind_mph);

      char icao[5], age[4] = "";
      meshwx::stationIcao(st.station, icao);
      if (wx.timeValid()) {
        uint32_t now = wx.nowMin();
        uikit::formatAge(age, sizeof(age), now > o.report_min ? (now - o.report_min) * 60 : 0);
      }
      snprintf(m.weather[2], n, "%s %s", icao, age);
    } else if (f.valid && f.fc.count > 0) {
      const meshwx::ForecastPeriod& pd = f.fc.p[0];
      char hi[6] = "--", lo[6] = "--";
      if (pd.high_f != meshwx::FC_TEMP_UNKNOWN) snprintf(hi, sizeof(hi), "%d", pd.high_f);
      if (pd.low_f != meshwx::FC_TEMP_UNKNOWN) snprintf(lo, sizeof(lo), "%d", pd.low_f);
      snprintf(m.weather[0], n, "Fcst %s", meshwx::skyShort(pd.cond & 0x0F));
      snprintf(m.weather[1], n, "%s/%s", hi, lo);
    } else {
      strcpy(m.weather[0], "No weather");
      if (!wx.hasChannel()) strcpy(m.weather[1], "no #meshwx");
    }

    uint8_t idx[MeshWXClient::MAX_WARNINGS];
    if (wx.listWarnings(idx, true) > 0) {
      // "TORNADO WATCH": the kind goes on its own line, so it is never cut off
      const char* name = meshwx::eventShortName(wx.warnSlot(idx[0]).event);
      const char* kind = strrchr(name, ' ');
      if (kind) {
        size_t len = min((size_t)(kind - name), n - 1);
        memcpy(m.weather[1], name, len);
        m.weather[1][len] = 0;
      }
      m.alert = true;
      StrHelper::strncpy(m.alert_text, kind ? kind + 1 : name, sizeof(m.alert_text));
    }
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
      bool selected = i == _wx_sel;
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
      bool selected = i == _wx_sel;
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
      return true;
    }
    if (c == KEY_DOWN) {
      if (_wx_sel + 1 < wxRowCount()) _wx_sel++;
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
       _page_active(false),
       sensors_lpp(200) { }

  bool isInSubState() const {
    return _wx_detail || _wx_pick;
  }

  // Leaves every detail view and edit, so that the page opened next starts at its top level.
  // List selections are kept.
  void resetModes() {
    _wx_detail = false;
    _wx_pick = false;
  }

  int render(DisplayDriver& display) override {
    _wx_blink = !_wx_blink;
    drawTopBar(display);

#if MESHWX_WEATHER
    if (_page == HomePage::WEATHER) {
      renderWeather(display);
    }
#endif
#if UI_SENSORS_PAGE == 1
    if (_page == HomePage::SENSORS) {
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
    }
#endif
    if (_needs_fast_refresh) return 1000;  // update live timers every second
    return 5000;   // next render after 5000 ms
  }

  bool handleInput(char c) override {
    bool handled = handlePageKey(c);
    if (!_page_active) _task->closePage();   // the page's top level was left with Back
    return handled;
  }

  bool handlePageKey(char c) {
#if MESHWX_WEATHER
    if (_page == HomePage::WEATHER) return handleWeatherKey(c);
#endif

#if UI_SENSORS_PAGE == 1
    if (c == KEY_ENTER && _page == HomePage::SENSORS) {
      _task->toggleGPS();
      next_sensors_refresh=0;
      return true;
    }
#endif
    // Generic CANCEL: close the page
    if (c == KEY_CANCEL) {
      _page_active = false;
      return true;
    }
    return false;
  }
};

// The home page: fills a DashModel from the firmware's state, Dashboard.cpp draws it.
class DashboardScreen : public UIScreen {
  UITask* _task;
  HomeScreen* _home;
  DashPanel _focus;

  // The conversations (channels and contacts) that received something last
  void fillMessages(DashModel& m, DisplayDriver& display, uint32_t now) {
    m.unread = _task->getMsgCount();
    const MessageLogEntry* shown[DASH_MAX_MESSAGES];
    for (int i = 0; i < _task->_msg_log_count && m.message_count < DASH_MAX_MESSAGES; i++) {
      const MessageLogEntry& e = _task->_msg_log[(_task->_msg_log_next - 1 - i + MSG_LOG_SIZE) % MSG_LOG_SIZE];
      if (e.is_sent) continue;
      bool seen = false;
      for (int k = 0; k < m.message_count; k++) seen |= convSame(shown[k]->conv, e.conv);
      if (seen) continue;

      shown[m.message_count] = &e;
      DashMessage& dm = m.messages[m.message_count++];
      display.translateUTF8ToBlocks(dm.name, e.origin, sizeof(dm.name));
      if (!m.time_valid || !HomeScreen::clockIsSet(e.timestamp)) dm.age_s = DASH_AGE_UNKNOWN;
      else dm.age_s = now > e.timestamp ? now - e.timestamp : 0;
    }
  }

  void fillSignals(DashModel& m) {
    unsigned long prune_ms = _home->signalPruneMs();
    _task->pruneStaleSignals(prune_ms);

    if (_task->_signal_count == 0) {
      // Something was heard, but no repeater is tracked (yet)
      if (_task->_last_rx_time > 0 && millis() - _task->_last_rx_time < prune_ms) {
        DashRepeater& r = m.repeaters[m.repeater_count++];
        r.id = _task->_last_rx_id;
        r.rx_bars = uikit::snrToBars(_task->_last_rx_snr_x4);
        r.tx_state = DASH_TX_PENDING;
        r.age_s = (millis() - _task->_last_rx_time) / 1000;
      }
      return;
    }

    uint8_t order[SIGNAL_MAX];   // best first
    _task->sortSignals(order);
    for (int i = 0; i < _task->_signal_count && i < DASH_MAX_REPEATERS; i++) {
      const DigitainoUI::SignalEntry& e = _task->_signals[order[i]];
      DashRepeater& r = m.repeaters[m.repeater_count++];
      r.id = e.id;
      r.rx_bars = e.has_rx ? uikit::snrToBars(e.rx_snr_x4) : -1;
      r.tx_state = e.has_tx ? DASH_TX_KNOWN : e.tx_failed ? DASH_TX_FAILED : DASH_TX_PENDING;
      if (e.has_tx) r.tx_bars = uikit::snrToBars(e.tx_snr_x4);
      r.age_s = (millis() - e.last_heard) / 1000;
    }
  }

  void fillPosition(DashModel& m) {
    strcpy(m.speed_unit, "mph");
#if ENV_INCLUDE_GPS == 1
    LocationProvider* nmea = sensors.getLocationProvider();
    if (!_task->getGPSState()) {
      m.gps = DASH_GPS_OFF;
    } else if (nmea == NULL || !nmea->isValid()) {
      m.gps = DASH_GPS_NO_FIX;
    } else {
      m.gps = DASH_GPS_FIX;
      m.satellites = constrain(nmea->satellitesCount(), 0L, 99L);
      float speed_mph = HomeScreen::speedMph(nmea);
      m.moving = isMoving(speed_mph);
      if (m.moving) {
        m.speed = (uint16_t)(speed_mph + 0.5f);
        strcpy(m.heading, HomeScreen::headingText(nmea));
      }
    }
#endif
    if (_task->hasConnection()) m.bluetooth = DASH_BT_CONNECTED;
    else if (!_task->isBluetoothEnabled()) m.bluetooth = DASH_BT_OFF;
    else m.bluetooth = DASH_BT_WAITING;
    m.bt_pin = the_mesh.getBLEPin();
  }

public:
  DashboardScreen(UITask* task, HomeScreen* home) : _task(task), _home(home), _focus(DASH_MESSAGES) { }

  int render(DisplayDriver& display) override {
    DashModel m;
    memset(&m, 0, sizeof(m));
    m.now_ms = millis();

    uint32_t now = _home->_rtc->getCurrentTime();
    m.time_valid = HomeScreen::clockIsSet(now);
    uint32_t local = now + _home->tzSecs();
    m.hour = (local / 3600) % 24;
    m.minute = (local / 60) % 60;
    m.batt_percent = lipoBattPercent(_task->getBattMilliVoltsAvg());
    m.muted = _home->_node_prefs->buzzer_quiet;

    fillMessages(m, display, now);
    fillSignals(m);
    fillPosition(m);
#if MESHWX_WEATHER
    _home->wxFillDash(m);
#else
    display.translateUTF8ToBlocks(m.node_name, _home->_node_prefs->node_name, sizeof(m.node_name));
    _home->formatDate(m.date, sizeof(m.date));
#endif

    renderDashboard(display, m, _focus);
    return dashRefreshMs(m);
  }

  bool handleInput(char c) override {
    if (c == KEY_CANCEL) {
      _task->gotoMenu(false);
    } else if (c == KEY_ENTER) {
      if (_focus == DASH_MESSAGES) {
        _task->openMessages(this);
        return true;
      }
      if (_focus == DASH_SIGNALS) {
        _task->openNodes(NodesScreen::V_SIGNALS, this);
        return true;
      }
#if ENV_INCLUDE_GPS == 1
      if (_focus == DASH_POSITION) {
        _task->openLocation(LOC_GPS, this);
        return true;
      }
#endif
#if MESHWX_WEATHER
      if (_focus == DASH_WEATHER) {
        _task->openPage(HomeScreen::WEATHER, this);
        return true;
      }
#endif
      _task->openSettings(this);
    } else {
      _focus = dashMoveFocus(_focus, c);
    }
    return true;
  }
};

// The main menu, and the quick-actions menu that opens over any screen. MenuTree.cpp holds
// their contents, this performs the actions.
class MenuScreen : public UIScreen {
  UITask* _task;
  HomeScreen* _home;
  MenuState _main;           // kept while a page opened from it is shown
  MenuState _quick;
  bool _in_quick;
  UIScreen* _quick_from;     // where the quick actions return to, NULL: the main menu
  uikit::ConfirmState _confirm;
  bool _confirming;
  bool _shutdown;

  // `date` must stay valid as long as the context is used
  MenuContext context(char* date, size_t len) const {
    MenuContext ctx = {};
    ctx.unread = _task->getMsgCount();
    ctx.muted = _home->_node_prefs->buzzer_quiet;
    ctx.gps_on = _task->getGPSState();
#if MESHWX_WEATHER
    ctx.weather_available = true;
#endif
    if (!_in_quick) {
      _home->formatDate(date, len);
      if (date[0]) ctx.root_right = date;
    }
    return ctx;
  }

  void closeQuick() {
    _in_quick = false;
    _task->guardEnter();
    if (_quick_from) _task->setCurrScreen(_quick_from);
  }

  void perform(MenuAction action) {
    switch (action) {
      case ACT_MESSAGES:  _task->openMessages(this); return;
      case ACT_CONTACTS:  _task->openNodes(NodesScreen::V_CONTACTS, this); return;
      case ACT_SIGNALS:   _task->openNodes(NodesScreen::V_SIGNALS, this); return;
      case ACT_NEARBY:    _task->openNodes(NodesScreen::V_NEARBY, this); return;
      case ACT_RECENT:    _task->openNodes(NodesScreen::V_RECENT, this); return;
#if MESHWX_WEATHER
      case ACT_WEATHER:   _task->openPage(HomeScreen::WEATHER, this); return;
#endif
#if ENV_INCLUDE_GPS == 1
      case ACT_GPS:       _task->openLocation(LOC_GPS, this); return;
      case ACT_NAV:       _task->openLocation(LOC_NAV, this); return;
#endif
      case ACT_RADIO:     _task->openRadio(RADIO_STATUS, this); return;
      case ACT_PACKETS:   _task->openRadio(RADIO_PACKETS, this); return;
      case ACT_SETTINGS:  _task->openSettings(this); return;
      case ACT_POWER_OFF:
        _confirm.yes_selected = false;
        _confirming = true;
        _task->guardEnter();
        return;
      case ACT_ADVERT:      _task->sendAdvert(); break;
      case ACT_TOGGLE_MUTE: _task->toggleMute(); break;
      case ACT_TOGGLE_GPS:  _task->toggleGPS(); break;
      case ACT_PROBE:       _task->startSignalProbe(true); break;
      default: break;
    }
    if (_in_quick) closeQuick();
  }

public:
  MenuScreen(UITask* task, HomeScreen* home)
     : _task(task), _home(home), _in_quick(false), _quick_from(NULL), _confirming(false), _shutdown(false) {
    _confirm.question = "Power off?";
    _confirm.yes_selected = false;
    char date[12];
    menuInit(_main, MENU_MAIN, context(date, sizeof(date)));
  }

  // At its first row, or where it was left when coming back from a page
  void showMain(bool keep_position) {
    _in_quick = false;
    _confirming = false;
    _shutdown = false;
    if (!keep_position) {
      char date[12];
      menuInit(_main, MENU_MAIN, context(date, sizeof(date)));
    }
  }

  void showQuick(UIScreen* from) {
    _in_quick = true;
    _confirming = false;
    _shutdown = false;
    _quick_from = from == this ? NULL : from;
    char date[12];
    menuInit(_quick, MENU_QUICK_ACTIONS, context(date, sizeof(date)));
  }

  bool isMainMenu() const { return !_in_quick && !_confirming; }
  // The screen the user is on, looking through the quick actions
  UIScreen* underlying() { return _in_quick && _quick_from ? _quick_from : this; }

  int render(DisplayDriver& display) override {
    char date[12];
    bool animated = _home->drawTopBar(display);
    renderMenu(display, _in_quick ? _quick : _main, context(date, sizeof(date)));
    if (_confirming) uikit::drawConfirm(display, _confirm);
    return animated ? 1000 : 5000;
  }

  bool handleInput(char c) override {
    if (_confirming) {
      uikit::ConfirmResult r = uikit::confirmKey(_confirm, c);
      if (r != uikit::CONFIRM_NONE) _confirming = false;
      if (r == uikit::CONFIRM_YES) _shutdown = true;
      return true;
    }
    char date[12];
    MenuResult r = menuKey(_in_quick ? _quick : _main, c, context(date, sizeof(date)));
    if (r.kind == MenuResult::ACTION) perform(r.action);
    else if (r.kind == MenuResult::EXIT) {
      if (_in_quick) closeQuick();
      else _task->gotoDashboard();
    }
    return true;
  }

  void poll() override {
    if (_shutdown && !_task->isButtonPressed()) {  // let go of the button before powering off
      _task->shutdown();
    }
  }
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
  applyUiFlags();
#if MESHWX_WEATHER
  _wx.begin(node_prefs);
#endif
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

  quickRepliesLoad();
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
  messages = new MessagesScreen(this, display);
  nodes = new NodesScreen(this);
#if ENV_INCLUDE_GPS == 1
  location = new LocationScreen(this);
#endif
  settings = new SettingsScreen(this);
  radio_pages = new RadioScreen(this);
  dashboard = new DashboardScreen(this, (HomeScreen*)home);
  menu = new MenuScreen(this, (HomeScreen*)home);
  _page_return = dashboard;
  setCurrScreen(splash);
}

void UITask::showAlert(const char* text, int duration_millis) {
  StrHelper::strncpy(_alert, text, sizeof(_alert));
  _alert_expiry = millis() + duration_millis;
}

// Toggle the repeater watch for a signal entry. Watching needs a confirmed multi-byte
// identity (>= 3 hash bytes, or a 1-byte prefix that's unique in the contacts DB) —
// we never watch a guess. Returns false if the identity is too ambiguous to watch, or if
// there is nothing to unwatch.
bool UITask::setWatchedSignal(const SignalEntry& se, bool on) {
  const uint8_t* h = (se.id_len >= 1) ? se.id_hash : &se.id;
  uint8_t hl = (se.id_len >= 1) ? se.id_len : 1;
  if (on) {
    ContactInfo ci;
    if (hl < 3) {
      if (the_mesh.lookupUniqueContact(h, hl, ci) != 1) return false;   // ambiguous/unknown — refuse
      h = ci.id.pub_key;
      hl = 3;
    }
    rememberRepeaterHash(h, hl);
    return setKnownWatched(h, hl, true);
  }
  // As isWatchedSignal() finds it, so that whatever is shown as watched can be unwatched
  return setKnownWatched(h, hl, false);
}

// More than one possible contact also counts: a probe can then find out which one it is
bool UITask::canPing(const SignalEntry& se) const {
  ContactInfo ci;
  return the_mesh.lookupUniqueContact(se.id_len ? se.id_hash : &se.id, se.id_len ? se.id_len : 1, ci) != 0;
}

bool UITask::setKnownWatched(const uint8_t* h, uint8_t hl, bool on) {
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


// Beep/vibrate for messages: only while no app is connected, unless "Beep with app" is on
bool UITask::shouldBeep() const {
  return (!hasConnection() || readUiFlags(_node_prefs->ui_flags).beep_with_app) && !_node_prefs->buzzer_quiet;
}

void UITask::onMessageRecv(mesh::Packet *pkt, const ContactInfo &from, uint8_t txt_type, uint32_t sender_timestamp, const char* text) {
  // we only want to show text messages on display, not cli data
  if (!(txt_type == TXT_TYPE_PLAIN || txt_type == TXT_TYPE_SIGNED_PLAIN)) return;

  newMsg(pkt->isRouteFlood() ? pkt->path_len : 0xFF, from.name, text, -1, pkt->path, from.id.pub_key);
  // Gate beep/vibration by iOS-synced notification rules (per-contact rule, falling back to global)
  if (the_mesh.shouldNotifyForContact(from.id.pub_key, text) && shouldBeep()) {
    notify(UIEventType::contactMessage);
  }
}

void UITask::onChannelMessageRecv(mesh::Packet *pkt, ChannelDetails& channel_details, const char* text) {
  int channel_idx = the_mesh.findChannelIdx(channel_details.channel);
  newMsg(pkt->isRouteFlood() ? pkt->path_len : 0xFF, channel_details.name, text, channel_idx, pkt->path, NULL);
  // Gate beep/vibration by iOS-synced notification rules (per-channel rule, falling back to global)
  if (the_mesh.shouldNotifyForChannel(channel_idx, text) && shouldBeep()) {
    notify(UIEventType::channelMessage);
  }
}

void UITask::onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t* path) {
  if (!hasConnection()) notify(UIEventType::newContactMessage);
}

void UITask::newMsg(uint8_t path_len, const char* from_name, const char* text, int channel_idx, const uint8_t* path, const uint8_t* contact_key) {
  // For DMs (path_len=0xFF), from_name is the contact name
  // For channel msgs (channel_idx>=0), from_name is the channel name
  const char* dm_contact = (channel_idx < 0) ? from_name : NULL;
  addToMsgLog(from_name, text, false, path_len, channel_idx, dm_contact, path, NULL, 0, contact_key);
  // Don't switch screens — just update the unread count (dashboard, status bar and menu)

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
      if (getMsgCount() > 0) {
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
  if (c != curr) guardEnter();
  curr = c;
  _next_refresh = 100;
}

// Home. Whatever was open is closed, so that it starts fresh the next time.
void UITask::gotoDashboard() {
  leavePage();
  setCurrScreen(dashboard);
}

void UITask::gotoMenu(bool keep_position) {
  leavePage();
  ((MenuScreen*)menu)->showMain(keep_position);
  setCurrScreen(menu);
}

void UITask::leavePage() {
  ((HomeScreen*)home)->resetModes();
  messages->reset();
  nodes->reset();
#if ENV_INCLUDE_GPS == 1
  location->reset();
#endif
  settings->reset();
  radio_pages->reset();
}

// Opens a page at its top level. Back from there returns to `from`: the dashboard or the menu.
void UITask::openPage(uint8_t page, UIScreen* from) {
  leavePage();
  HomeScreen* hs = (HomeScreen*)home;
  hs->_page = page;
  hs->_page_active = true;
  _page_return = from;
  guardEnter();   // also when another page was already shown
  setCurrScreen(home);
}

// The conversations. Back from there returns to `from`: the dashboard or the menu.
void UITask::openMessages(UIScreen* from) {
  leavePage();
  messages->open();
  _page_return = from;
  setCurrScreen(messages);
}

// A list of the Mesh nodes section (NodesScreen::View). Back from there returns to `from`.
void UITask::openNodes(uint8_t list, UIScreen* from) {
  leavePage();
  nodes->open((NodesScreen::View)list);
  _page_return = from;
  setCurrScreen(nodes);
}

void UITask::backToNodes() { setCurrScreen(nodes); }
void UITask::showMessages() { setCurrScreen(messages); }
void UITask::replyTo(const ContactInfo& contact) { messages->openReply(contact); }
void UITask::askLocation(const ContactInfo& contact) { messages->openLocation(contact); }

bool UITask::drawStatusBar(DisplayDriver& display, uint8_t flags) { return ((HomeScreen*)home)->drawTopBar(display, flags); }
int32_t UITask::tzSecs() const { return ((HomeScreen*)home)->tzSecs(); }
int UITask::sortedPeople(uint16_t* out, int max) { return NodesScreen::bestContacts(out, max, NODES_PEOPLE); }

// A path search that was started from a message. Back from there returns to it.
void UITask::showPathSearch(const ContactInfo& contact, uint32_t est_timeout) {
  nodes->openPathSearch(contact, est_timeout);
  setCurrScreen(nodes);
}

void UITask::backToMessages() {
  if (messages->isAtTop()) messages->open();   // something else was opened there in between
  setCurrScreen(messages);
}

#if ENV_INCLUDE_GPS == 1
// GPS or Navigation (a LocationPage). Back from there returns to `from`.
void UITask::openLocation(uint8_t page, UIScreen* from) {
  leavePage();
  location->open((LocationPage)page);
  _page_return = from;
  setCurrScreen(location);
}

// Navigation to this waypoint, asked for in Mesh nodes. Back from there returns to it.
void UITask::navigateTo(float lat, float lon, const char* name) {
  location->navigate(lat, lon, name);
  setCurrScreen(location);
}
#endif

// Back from there returns to `from`.
void UITask::openSettings(UIScreen* from) {
  leavePage();
  settings->open();
  _page_return = from;
  setCurrScreen(settings);
}

// Radio status or Packet log (a RadioPage). Back from there returns to `from`.
void UITask::openRadio(uint8_t page, UIScreen* from) {
  leavePage();
  radio_pages->open((RadioPage)page);
  _page_return = from;
  setCurrScreen(radio_pages);
}

// From Radio status. Back from there returns to it.
void UITask::openRadioSettings() {
  settings->openRadio();
  setCurrScreen(settings);
}

void UITask::backToRadio() { setCurrScreen(radio_pages); }

void UITask::closePage() {
  if (_page_return == menu) gotoMenu(true);
  else gotoDashboard();
}

void UITask::openQuickActions() {
  MenuScreen* m = (MenuScreen*)menu;
  if (curr == menu && !m->isMainMenu()) return;   // already open, or a question needs an answer
  m->showQuick(curr);
  guardEnter();   // also when opened over the main menu
  setCurrScreen(menu);
}

#if MESHWX_WEATHER
void UITask::gotoWeatherAlerts() {
  HomeScreen* hs = (HomeScreen*)home;
  UIScreen* on = curr == menu ? ((MenuScreen*)menu)->underlying() : curr;
#if ENV_INCLUDE_GPS == 1
  if (on == location && !location->isIdle()) return;
#else
  UIScreen* location = NULL;
#endif
  if (on != dashboard && on != menu && on != home && on != messages && on != nodes && on != location && on != settings
      && on != radio_pages) return;
  if (on == messages && !messages->isIdle()) return;   // writing or picking something: leave it be
  if (on == nodes && !nodes->isIdle()) return;
  if (on == settings && !settings->isIdle()) return;
  if (on == radio_pages && !radio_pages->isIdle()) return;
  if (on == home && hs->isInSubState()) return;
  openPage(HomeScreen::WEATHER, dashboard);
  hs->_wx_view = HomeScreen::WXV_ALERTS;
  hs->_wx_sel = 0;
}
#endif

void UITask::sendAdvert() {
  notify(UIEventType::ack);
  mesh::Packet* pkt = (_node_prefs->advert_loc_policy == ADVERT_LOC_NONE)
      ? the_mesh.createSelfAdvert(_node_prefs->node_name)
      : the_mesh.createSelfAdvert(_node_prefs->node_name, _sensors->node_lat, _sensors->node_lon);
  if (pkt) {
    the_mesh.sendZeroHop(pkt);
    showAlert("Advert sent!", 1000);
  } else {
    showAlert("Advert failed..", 1000);
  }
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
  entry.hops = hop_count;
  // Store as many complete hops as fit in entry.path[] buffer
  uint8_t max_hops = sizeof(entry.path) / hash_size;
  uint8_t stored = (hop_count > max_hops) ? max_hops : hop_count;
  if (path == NULL) stored = 0;
  entry.path_len = stored;
  if (stored > 0) memcpy(entry.path, path, (size_t)stored * hash_size);
  _pkt_log_next = (_pkt_log_next + 1) % PACKET_LOG_SIZE;
  if (_pkt_log_count < PACKET_LOG_SIZE) _pkt_log_count++;
  _pkt_serial++;
}

static const PacketLogEntry* packetAt(void* ctx, uint8_t pos) {
  const UITask* task = (const UITask*)ctx;
  return &task->_pkt_log[(task->_pkt_log_next - 1 - pos + PACKET_LOG_SIZE) % PACKET_LOG_SIZE];
}

PacketLog UITask::packetLog() {
  static_assert(PACKET_LOG_SIZE < UINT8_MAX, "positions are uint8_t");
  return { (uint8_t)_pkt_log_count, _pkt_serial, packetAt, this };
}

void UITask::addToMsgLog(const char* origin, const char* text, bool is_sent, uint8_t path_len, int channel_idx, const char* contact_name, const uint8_t* path, const uint8_t* packet_hash, uint32_t expected_ack, const uint8_t* contact_key) {
  auto& entry = _msg_log[_msg_log_next];
  entry.serial = ++_msg_serial;
  entry.unread = !is_sent;
  entry.timestamp = the_mesh.getRTCClock()->getCurrentTime();
  strncpy(entry.origin, origin, sizeof(entry.origin) - 1);
  entry.origin[sizeof(entry.origin) - 1] = '\0';
  strncpy(entry.text, text, sizeof(entry.text) - 1);
  entry.text[sizeof(entry.text) - 1] = '\0';
  entry.is_sent = is_sent;
  entry.resent = false;
  // path_len is the encoded packet path_length byte: low 6 bits = hop count, top 2 bits = hash_size - 1
  // 0xFF is the DM sentinel; we store decoded hop count in entry.path_len (or 0xFF for DM)
  uint8_t hop_count = (path_len == 0xFF) ? 0 : (path_len & 0x3F);
  uint8_t hash_size = (path_len == 0xFF) ? 1 : ((path_len >> 6) + 1);
  entry.path_len = (path_len == 0xFF) ? 0xFF : hop_count;
  entry.path_hash_size = hash_size;
  if (channel_idx >= 0) {
    ChannelDetails ch;
    bool known = the_mesh.getChannel(channel_idx, ch);
    entry.conv = convChannel(channel_idx, known ? ch.channel.secret : NULL, known ? ch.name : origin);
  } else {
    entry.conv = convPerson(contact_key, contact_name);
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
    _manual_ping_id = 0;   // or a later automatic ping of that repeater would report as the user's
  }
  entry.expected_ack = expected_ack;
  memset(entry.older_acks, 0, sizeof(entry.older_acks));
  entry.delivered = false;

  _msg_log_next = (_msg_log_next + 1) % MSG_LOG_SIZE;
  if (_msg_log_count < MSG_LOG_SIZE) _msg_log_count++;
}

// The messages, newest first
ConvLog UITask::msgLog() {
  return { (uint8_t)_msg_log_count, [](void* ctx, uint8_t pos) -> const ConvEntry* {
    UITask* t = (UITask*)ctx;
    return &t->_msg_log[(t->_msg_log_next - 1 - pos + MSG_LOG_SIZE) % MSG_LOG_SIZE];
  }, this };
}

int UITask::getMsgCount() { return convUnread(msgLog()); }

void UITask::markRead(const ConvId& conv) {
  for (int i = 0; i < _msg_log_count; i++) {
    if (convSame(_msg_log[i].conv, conv)) _msg_log[i].unread = false;
  }
}

void UITask::updateMsgLogRetry(const char* text, const char* contact_name, const uint8_t* packet_hash, uint32_t expected_ack, const uint8_t* contact_key) {
  ConvId to = convPerson(contact_key, contact_name);
  for (int i = 0; i < _msg_log_count; i++) {
    int idx = (_msg_log_next - 1 - i + MSG_LOG_SIZE) % MSG_LOG_SIZE;
    auto& entry = _msg_log[idx];
    if (!entry.is_sent) continue;
    if (!convSame(entry.conv, to)) continue;
    if (strcmp(entry.text, text) != 0) continue;
    // Found matching entry — update for retry
    if (packet_hash) memcpy(entry.packet_hash, packet_hash, MAX_HASH_SIZE);
    entry.addExpectedAck(expected_ack);
    entry.tx_count++;
    entry.heard_repeats = 0;
    entry.repeat_path_len = 0;
    entry.delivered = false;
    return;
  }
  // No match found — add as new entry
  addToMsgLog("You", text, true, 0, -1, contact_name, NULL, packet_hash, expected_ack, contact_key);
}

void UITask::onAckReceived(uint32_t ack_hash, int16_t rssi, int8_t snr_x4) {
  if (ack_hash == 0) return;
  for (int i = 0; i < _msg_log_count; i++) {
    int idx = (_msg_log_next - 1 - i + MSG_LOG_SIZE) % MSG_LOG_SIZE;
    auto& entry = _msg_log[idx];
    if (!entry.is_sent) continue;
    if (entry.isChannel()) continue;
    if (entry.isAckedBy(ack_hash)) {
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
  if (nodes) nodes->onPath(contact, rssi, snr_x4);
}

void UITask::onTelemetryResponse(const ContactInfo& contact, float voltage, float temperature, float gps_lat, float gps_lon) {
  if (nodes) nodes->onTelemetry(contact, voltage, temperature, gps_lat, gps_lon);
}

void UITask::onStatusResponse(const ContactInfo& contact, uint32_t uptime_secs, uint16_t batt_mv) {
  if (nodes) nodes->onStatus(contact, uptime_secs, batt_mv);
}

// The mesh waits for the answer to one ping only. When a page sends one, the automatic ping
// that is under way is sent again afterwards: the answer would be taken for its own.
void UITask::postponeAutoPing() {
  if (!_auto_ping_pending) return;
  _auto_ping_pending = false;
  _auto_ping_next_time = millis() + 1000;
}

void UITask::onPingResponse(uint32_t latency_ms, float snr_there, float snr_back) {
  if (!nodes) return;

  // Handle auto-ping response
  if (_auto_ping_pending) {
    _auto_ping_pending = false;
    // Find matching entry and fill TX data
    for (uint8_t i = 0; i < _signal_count; i++) {
      if (_signals[i].id == _auto_ping_current_id) {
        _signals[i].tx_snr_x4 = (int8_t)(snr_there * 4);
        _signals[i].has_tx = true;
        _signals[i].tx_failed = false;
        _signals[i].fail_count = 0;
        _signals[i].tx_count++;
        _signals[i].last_tx_time = millis();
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
  const uint8_t* pinged = nodes->onPing(latency_ms, snr_there, snr_back);
  if (!pinged) return;

  // Update (or create) this repeater's entry with both TX+RX — don't wipe the
  // other tracked repeaters. We know the pinged contact's full pub_key, so store up to
  // 3 bytes: that keeps the entry unambiguous vs another repeater with the same 1st byte.
  uint8_t repeater_id = pinged[0];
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
    setSignalHash(_signals[idx], pinged, 3);
  } else if (_signals[idx].id_len < 3) {
    setSignalHash(_signals[idx], pinged, 3);  // enrich a short/1-byte entry
  }
  rememberRepeaterHash(pinged, 3);   // persist: acked ping confirms identity
  _signals[idx].tx_snr_x4 = (int8_t)(snr_there * 4);
  _signals[idx].has_tx = true;
  _signals[idx].tx_failed = false;
  _signals[idx].fail_count = 0;
  _signals[idx].tx_count++;
  _signals[idx].last_tx_time = millis();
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

void UITask::onDiscoverResponse(uint8_t node_type, int8_t rx_snr_x4, int8_t tx_snr_x4, int16_t rssi, uint8_t path_len, const uint8_t* pub_key, uint8_t pub_key_len) {
  if (!nodes) return;

  if (_probe_active && node_type == ADV_TYPE_REPEATER && pub_key_len >= 1) {
    onProbeAnswer(pub_key, pub_key_len, rx_snr_x4, tx_snr_x4);
  }

  // Nearby scan (never at the same time). The low 6 bits of path_len are the hop count.
  nodes->onDiscovered(node_type, rx_snr_x4, tx_snr_x4, rssi, path_len & 0x3F, pub_key, pub_key_len);
}

/*
  hardware-agnostic pre-shutdown activity should be done here
*/
void UITask::shutdown(bool restart){

  the_mesh.savePendingContacts();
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

// Holding a direction on the keyboard, or while a setting is edited, repeats it. Returns the key when it is time, else 0.
char UITask::repeatDirection() {
#if UI_HAS_JOYSTICK
  static const struct { MomentaryButton* btn; uint8_t key; } dirs[] = {
    { &joystick_left, KEY_LEFT }, { &joystick_right, KEY_RIGHT }, { &joystick_up, KEY_UP }, { &joystick_down, KEY_DOWN },
  };
  bool active = ((curr == messages && messages->isTyping()) || (curr == settings && settings->isEditing()))
      && _display != NULL && _display->isOn();
  for (auto& d : dirs) {
    if (!active || !d.btn->isPressed()) continue;
    if (_held_dir != d.key) {
      _held_dir = d.key;
      _next_repeat = millis() + KEY_REPEAT_DELAY_MILLIS;
    } else if ((long)(millis() - _next_repeat) >= 0) {
      _next_repeat = millis() + KEY_REPEAT_MILLIS;
      d.btn->cancelClick();   // no click on release and no long press for this hold
      return d.key;
    }
    return 0;
  }
  _held_dir = 0;
#endif
  return 0;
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
    c = handleLongPress(KEY_ENTER);
    if (c != 0 && !(curr == messages && messages->isKeyboard())) {
      openQuickActions();
      c = 0;
    }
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
  } else if (ev == BUTTON_EVENT_LONG_PRESS) {
    // Home from anywhere, except that a message being written is never thrown away. Never CLI
    // rescue: that is for the joystick, and nothing happens here while it would apply.
    if (millis() - ui_started_at >= RESCUE_WINDOW_MILLIS && checkDisplayOn(KEY_CANCEL) != 0 && !(curr == messages && messages->hasDraft())) {
      gotoDashboard();
    }
  }
  if (c == 0) c = repeatDirection();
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

  if (c == KEY_ENTER && millis() - _enter_guard_start < ENTER_GUARD_MILLIS) c = 0;

  if (c != 0 && curr) {
    curr->handleInput(c);
    extendAutoOff();   // extend auto-off timer
    _next_refresh = 100;  // trigger refresh
  }

  userLedHandler();

  // Process auto-ping queue. Not during a probe: packets heard meanwhile can queue
  // pings, and sending them would drown out the answers.
  if (_auto_ping_queue_count > 0 && !_auto_ping_pending && !_probe_active &&
      _auto_ping_next < _auto_ping_queue_count &&
      millis() >= _auto_ping_next_time) {
    if (!nodes->isPinging()) {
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

    // A probe also measures repeaters that can't be pinged. Nothing refreshes their TX value:
    // keep it as long as a repeater is kept without being heard, then it is unknown again.
    // Here and not in the sweep below, which does not run with automatic pings off.
    for (uint8_t i = 0; i < _signal_count; i++) {
      if (_signals[i].has_tx && millis() - _signals[i].last_tx_time > silent_ms && !canPing(_signals[i])) _signals[i].has_tx = false;
    }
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
      bool refresh_stale = tx_age > best_interval && _signals[best].has_tx && canPing(_signals[best]);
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
      bool refresh_stale = txa > 120000UL / td && _signals[i].has_tx && canPing(_signals[i]);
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
    if (_signal_count == 0) showAlert("No repeaters found", 1500);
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

#if ENV_INCLUDE_GPS == 1
  location->track();
#endif
  if (curr) curr->poll();
  if (curr != nodes) nodes->poll();   // a scan or request goes on under the quick actions

  if (_display != NULL && _display->isOn()) {
    if (millis() >= _next_refresh && curr) {
      UIScreen* drawn;
      int delay_millis;
      do {   // again if a page found that it has to close
        drawn = curr;
        _display->startFrame();
        delay_millis = curr->render(*_display);
      } while (curr != drawn);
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
    if (autoOffDue()) {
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
  if (millis() - ui_started_at < RESCUE_WINDOW_MILLIS) {   // long press in first 8 seconds since startup -> CLI/rescue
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

bool UITask::startSignalProbe(bool manual) {
  if (!nodes) return false;

  if (manual) {
    // Asked for by the user: only the user's own exchanges are in the way (a Nearby scan, a
    // ping from a contact's card). Automatic pings give way: they are cancelled below, and
    // with automatic pings on there is one queued or in flight much of the time.
    if (nodes->isScanning() || nodes->isPinging()) {
      showAlert("Busy, try again", 1200);
      return false;
    }
    if (_probe_active) {   // an automatic probe is already listening: its answers are the result
      showAlert("Signal probe...", 2000);
      return true;
    }
  } else if (_probe_active || nodes->isScanning() || _auto_ping_queue_count > 0 || _auto_ping_pending || nodes->isPinging()) {
    return false;   // an automatic probe waits for everything else
  }
  if (curr == messages && !messages->isIdle()) return false;

  // Start discovery scan
  _probe_scan_tag = random(1, 0x7FFFFFFF);
  the_mesh.startDiscoveryScan(_probe_scan_tag);
  _probe_active = true;
  _probe_timeout = millis() + 8000;
  _probe_done = true;

  // Cancel in-flight pings (don't wipe signal entries — new discoveries merge in). An answer
  // that still comes is ignored: onPingResponse() finds nothing waiting for it.
  _auto_ping_queue_count = 0;
  _auto_ping_next = 0;
  _auto_ping_pending = false;
  _manual_ping_id = 0;

  if (manual) {
    showAlert("Signal probe...", 2000);
  }
  return true;
}

char UITask::handleTripleClick(char c) {
  MESH_DEBUG_PRINTLN("UITask: triple click triggered");
  checkDisplayOn(c);
  toggleMute();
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

// False: none was found, so it cannot be switched either
bool UITask::hasGPS() {
  int num = _sensors != NULL ? _sensors->getNumSettings() : 0;
  for (int i = 0; i < num; i++) {
    if (strcmp(_sensors->getSettingName(i), "gps") == 0) return true;
  }
  return false;
}

void UITask::extendAutoOff() {
  _auto_off_delay = _node_prefs->ui_auto_off_delay;
  _auto_off = millis() + _auto_off_delay * 1000;
}

bool UITask::autoOffDue() {
  if (_node_prefs->ui_auto_off_delay != _auto_off_delay) extendAutoOff();   // changed by the app: starts now
  return _auto_off_delay > 0 && millis() > _auto_off;   // 0 = stay on
}

void UITask::toggleGPS() { setGPS(!getGPSState()); }

void UITask::setGPS(bool on, bool alert) {
  if (!hasGPS()) return;
  _node_prefs->getGpsPrefs()->setGpsEnabled(*_sensors, on);
  notify(UIEventType::ack);
  the_mesh.savePrefs();
  if (alert) showAlert(_node_prefs->gps_enabled ? "GPS: Enabled" : "GPS: Disabled", 800);
  _next_refresh = 0;
}

// Take one fix now, without changing the GPS setting ("set ui.gps_action once"). False: it can't.
bool UITask::triggerGPS() {
  LocationProvider* gps = _sensors != NULL ? _sensors->getLocationProvider() : NULL;
  bool ok = gps != NULL && !(gps->hasHardwareEnableState() && !gps->isHardwareEnabled())
      && gps->startOnce();
  if (ok) notify(UIEventType::ack);
  _next_refresh = 0;
  return ok;
}

void UITask::toggleMute() {
#ifdef PIN_BUZZER
  setMuted(!_node_prefs->buzzer_quiet);
  showAlert(_node_prefs->buzzer_quiet ? "Muted" : "Unmuted", 800);
  _next_refresh = 0;  // trigger refresh
#endif
}

void UITask::setMuted(bool muted) {
#ifdef PIN_BUZZER
  buzzer.quiet(muted);
  _node_prefs->buzzer_quiet = muted;
  the_mesh.savePrefs();
  if (!muted) notify(UIEventType::ack);
#endif
}

void UITask::setUiFlags(uint8_t flags) {
  _node_prefs->ui_flags = flags;
  applyUiFlags();
  the_mesh.savePrefs();
}

// What the ping engine in DigitainoUI needs of them
void UITask::applyUiFlags() {
  UiFlags flags = readUiFlags(_node_prefs->ui_flags);
  _auto_tx_enabled = flags.auto_ping;
  _motion_mode = flags.motion;
}
