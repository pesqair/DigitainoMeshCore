#pragma once

// The home page: four panels (messages, signals, position, weather) in a 2x2
// grid. Pure: the caller fills a DashModel, nothing here reads firmware state.
// All strings must already be in the display's character set (run node and
// contact names through translateUTF8ToBlocks first).

#include "UIKit.h"

enum DashPanel : uint8_t { DASH_MESSAGES, DASH_SIGNALS, DASH_POSITION, DASH_WEATHER };

enum DashTxState : uint8_t { DASH_TX_KNOWN, DASH_TX_PENDING, DASH_TX_FAILED };
enum DashGpsState : uint8_t { DASH_GPS_OFF, DASH_GPS_NO_FIX, DASH_GPS_FIX };
enum DashBtState : uint8_t { DASH_BT_OFF, DASH_BT_WAITING, DASH_BT_CONNECTED };

static const uint8_t DASH_MAX_MESSAGES = 2;
static const uint8_t DASH_MAX_REPEATERS = 4;
static const uint8_t DASH_LINE_CHARS = 10;   // width of one line in a panel

static const uint32_t DASH_AGE_UNKNOWN = UINT32_MAX;

// A conversation: a channel or a contact
struct DashMessage {
  char name[DASH_LINE_CHARS + 1];   // cut to fit beside the age
  uint32_t age_s;                   // of its newest received message, DASH_AGE_UNKNOWN: not shown
};

struct DashRepeater {
  uint8_t id;             // shown as two hex digits
  int8_t rx_bars;         // 0..4, or -1 when unknown
  uint8_t tx_bars;        // 0..4, only used with DASH_TX_KNOWN
  DashTxState tx_state;
  uint32_t age_s;
};

struct DashModel {
  uint32_t now_ms;        // only used for blinking

  // Top-left strip
  bool time_valid;
  uint8_t hour, minute;   // local time, 24 h
  uint8_t batt_percent;
  bool muted;

  // Messages: the most recently active conversations, newest first, each one once
  uint16_t unread;
  uint8_t message_count;
  DashMessage messages[DASH_MAX_MESSAGES];

  // Signals, best first
  uint8_t repeater_count;
  DashRepeater repeaters[DASH_MAX_REPEATERS];

  // Position
  DashGpsState gps;
  uint8_t satellites;
  bool moving;            // false: speed shows as 0 and no heading
  uint16_t speed;         // in speed_unit
  char speed_unit[5];     // "mph", "km/h"
  char heading[4];        // "N", "NW", "NNW"
  DashBtState bluetooth;
  uint32_t bt_pin;        // shown with DASH_BT_WAITING, 0 = no PIN

  // Weather
  bool weather_available;               // false: node_name and date instead
  char weather[3][DASH_LINE_CHARS + 1];
  bool alert;                           // replaces line 3 with a blinking "!" + alert_text
  char alert_text[DASH_LINE_CHARS];     // without the "!"
  char node_name[DASH_LINE_CHARS + 1];
  char date[DASH_LINE_CHARS + 1];
};

void renderDashboard(DisplayDriver& d, const DashModel& m, DashPanel focus);
DashPanel dashMoveFocus(DashPanel focus, char key);
// Milliseconds until the dashboard needs to be drawn again.
int dashRefreshMs(const DashModel& m);
