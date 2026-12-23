#include "Dashboard.h"

#include <stdio.h>
#include "icons.h"

using namespace uikit;

static const int DIVIDER_X = 63;
static const int DIVIDER_Y = 38;
static const int STRIP_LINE_Y = 12;
static const uint32_t BLINK_MS = 500;

static const int LEFT_X = 2;                                       // text in the left panels
static const int RIGHT_X = 67;                                     // text in the right panels
static const int LEFT_END = LEFT_X + DASH_LINE_CHARS * CHAR_W;     // right-align anchor

// Each panel is 25 rows: one blank row, then three 8px text cells. That leaves
// room for descenders without lines touching each other or the screen edge.
static const uint8_t TOP_LINES[3] = { 14, 22, 30 };
static const uint8_t BOTTOM_LINES[3] = { 40, 48, 56 };

struct Rect { uint8_t x, y, w, h; };

// Indexed by DashPanel. None of them covers a divider.
static const Rect PANELS[4] = {
  { 0, 13, 63, 25 }, { 64, 0, 64, 38 }, { 0, 39, 63, 25 }, { 64, 39, 64, 25 },
};

static void drawLine(DisplayDriver& d, int x, int y, const char* s) {
  drawTextClipped(d, x, y, DASH_LINE_CHARS, s);
}

static void drawStrip(DisplayDriver& d, const DashModel& m) {
  char buf[8];
  if (m.time_valid) {
    snprintf(buf, sizeof(buf), "%02u:%02u", m.hour % 24u, m.minute % 60u);
  } else {
    strcpy(buf, "--:--");
  }
  d.setCursor(1, 3);
  d.print(buf);

  const int batt_x = DIVIDER_X - 1 - BATTERY_W;
  drawBattery(d, batt_x, 0, m.batt_percent);
  if (m.muted) d.drawXbm(batt_x - 9, 3, muted_icon, 8, 8);
}

static void drawMessages(DisplayDriver& d, const DashModel& m) {
  char buf[16];
  if (m.unread == 0) strcpy(buf, "No unread");
  else if (m.unread > 99) strcpy(buf, "99+ unread");
  else snprintf(buf, sizeof(buf), "%u unread", (unsigned)m.unread);
  drawLine(d, LEFT_X, TOP_LINES[0], buf);

  for (int i = 0; i < m.message_count && i < DASH_MAX_MESSAGES; i++) {
    if (m.messages[i].age_s == DASH_AGE_UNKNOWN) {
      drawLine(d, LEFT_X, TOP_LINES[i + 1], m.messages[i].name);
      continue;
    }
    formatAge(buf, sizeof(buf), m.messages[i].age_s);
    d.drawTextRightAlign(LEFT_END, TOP_LINES[i + 1], buf);
    drawTextClipped(d, LEFT_X, TOP_LINES[i + 1], DASH_LINE_CHARS - 1 - (int)strlen(buf), m.messages[i].name);
  }
}

static void drawSignals(DisplayDriver& d, const DashModel& m) {
  if (m.repeater_count == 0) {
    drawLine(d, RIGHT_X, 3, "No signal");
    return;
  }
  char buf[8];
  for (int i = 0; i < m.repeater_count && i < DASH_MAX_REPEATERS; i++) {
    const DashRepeater& r = m.repeaters[i];
    // The first row sits in the taller strip, so its bars are bigger
    int y = i ? TOP_LINES[i - 1] : 3;
    int bars_y = i ? y : 2;
    int bars_h = i ? 7 : 10;

    snprintf(buf, sizeof(buf), "%02X", (unsigned)r.id);
    d.setCursor(RIGHT_X, y);
    d.print(buf);
    drawSignalBars(d, 81, bars_y, r.rx_bars, false, bars_h);
    if (r.tx_state == DASH_TX_KNOWN) {
      drawSignalBars(d, 95, bars_y, r.tx_bars, true, bars_h);
    } else {
      d.setCursor(98, y);
      d.print(r.tx_state == DASH_TX_PENDING ? "?" : "X");
    }
    formatAge(buf, sizeof(buf), r.age_s);
    d.setCursor(109, y);
    d.print(buf);
  }
}

static void drawPosition(DisplayDriver& d, const DashModel& m) {
  char buf[24];
  if (m.gps == DASH_GPS_FIX) {
    snprintf(buf, sizeof(buf), "GPS %u sat", m.satellites > 99 ? 99u : (unsigned)m.satellites);
    drawLine(d, LEFT_X, BOTTOM_LINES[0], buf);

    if (m.moving) {
      unsigned speed = m.speed > 999 ? 999 : m.speed;
      int len = snprintf(buf, sizeof(buf), "%u%.4s %.3s", speed, m.speed_unit, m.heading);
      // "120km/h NNW" is one too long: a cut heading would be wrong, so drop the space
      if (len > DASH_LINE_CHARS) snprintf(buf, sizeof(buf), "%u%.4s%.3s", speed, m.speed_unit, m.heading);
    } else {
      snprintf(buf, sizeof(buf), "0%.4s", m.speed_unit);
    }
    drawLine(d, LEFT_X, BOTTOM_LINES[1], buf);
  } else {
    drawLine(d, LEFT_X, BOTTOM_LINES[0], m.gps == DASH_GPS_OFF ? "GPS off" : "GPS no fix");
  }

  if (m.bluetooth == DASH_BT_WAITING && m.bt_pin == 0) {
    drawLine(d, LEFT_X, BOTTOM_LINES[2], "BT wait");
  } else if (m.bluetooth == DASH_BT_WAITING) {
    snprintf(buf, sizeof(buf), "Pin %06lu", (unsigned long)(m.bt_pin % 1000000));
    drawLine(d, LEFT_X, BOTTOM_LINES[2], buf);
  } else {
    drawLine(d, LEFT_X, BOTTOM_LINES[2], m.bluetooth == DASH_BT_CONNECTED ? "BT ok" : "BT off");
  }
}

static bool alertShown(const DashModel& m) { return m.weather_available && m.alert; }

static void drawWeather(DisplayDriver& d, const DashModel& m) {
  if (!m.weather_available) {
    drawLine(d, RIGHT_X, BOTTOM_LINES[0], m.node_name);
    drawLine(d, RIGHT_X, BOTTOM_LINES[1], m.date);
    return;
  }
  drawLine(d, RIGHT_X, BOTTOM_LINES[0], m.weather[0]);
  drawLine(d, RIGHT_X, BOTTOM_LINES[1], m.weather[1]);
  if (!alertShown(m)) {
    drawLine(d, RIGHT_X, BOTTOM_LINES[2], m.weather[2]);
  } else {
    if ((m.now_ms / BLINK_MS) % 2 == 0) {
      d.setCursor(RIGHT_X, BOTTOM_LINES[2]);
      d.print("!");
    }
    drawTextClipped(d, RIGHT_X + CHAR_W, BOTTOM_LINES[2], DASH_LINE_CHARS - 1, m.alert_text);
  }
}

void renderDashboard(DisplayDriver& d, const DashModel& m, DashPanel focus) {
  d.setTextSize(1);
  d.setColor(UIColor::primary_txt);
  d.fillRect(DIVIDER_X, 0, 1, SCREEN_H);
  d.fillRect(0, DIVIDER_Y, SCREEN_W, 1);
  d.fillRect(0, STRIP_LINE_Y, DIVIDER_X, 1);
  drawStrip(d, m);

  const Rect& f = PANELS[focus & 3];
  d.fillRect(f.x, f.y, f.w, f.h);

  for (uint8_t p = 0; p < 4; p++) {
    d.setColor(p == focus ? UIColor::window_bkg : UIColor::primary_txt);
    switch (p) {
      case DASH_MESSAGES: drawMessages(d, m); break;
      case DASH_SIGNALS:  drawSignals(d, m); break;
      case DASH_POSITION: drawPosition(d, m); break;
      case DASH_WEATHER:  drawWeather(d, m); break;
    }
  }
  d.setColor(UIColor::primary_txt);
}

DashPanel dashMoveFocus(DashPanel focus, char key) {
  uint8_t f = focus;   // bit 0 = column, bit 1 = row
  switch ((uint8_t)key) {
    case KEY_LEFT:  f &= ~1; break;
    case KEY_RIGHT: f |= 1; break;
    case KEY_UP:    f &= ~2; break;
    case KEY_DOWN:  f |= 2; break;
  }
  return (DashPanel)f;
}

int dashRefreshMs(const DashModel& m) {
  return alertShown(m) ? (int)BLINK_MS : 1000;
}
