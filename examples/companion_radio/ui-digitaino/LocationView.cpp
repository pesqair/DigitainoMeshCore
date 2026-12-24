#include "LocationView.h"

#include <math.h>
#include <stdio.h>

using namespace uikit;

static const int TEXT_X = 2;
static const char HINT[] = "Press for actions";
static const char SWITCH_OFF[] = "GPS switch is off";

// The compass: the letters stand on a circle of ROSE_R around its center, which makes them
// fill the height below the header exactly. The waypoint moves on a smaller circle inside
// them. The arrow stays clear of both, so it is smaller while there is a waypoint.
static const int ROSE_X = 109, ROSE_Y = 44;
static const int ROSE_R = 16;
static const float WAYPOINT_R = 9.4f;
static const float ARROW_R = 9.4f, ARROW_WAYPOINT_R = 5.3f;

static int rowY(uint8_t row) { return LIST_Y + row * LIST_ROW_H; }

static void drawText(DisplayDriver& d, int y, const char* text) {
  d.drawTextEllipsized(TEXT_X, y, SCREEN_W - TEXT_X, text);
}

static void drawCentered(DisplayDriver& d, int y, const char* text) { d.drawTextCentered(SCREEN_W / 2, y, text); }

void formatPosition(char* buf, size_t n, GeoPoint p) {
  snprintf(buf, n, "%.5f %.5f", p.lat / 1000000.0, p.lon / 1000000.0);
}

static void formatSatellites(char* buf, size_t n, const LocationModel& m) {
  snprintf(buf, n, "%u sat", m.satellites > 99 ? 99u : (unsigned)m.satellites);
}

// "65mph NNW", or just "0mph"
static void formatMotion(char* buf, size_t n, const LocationModel& m) {
  char speed[8];
  formatSpeed(speed, sizeof(speed), m.mph);
  bool heading = m.has_course && isMoving(m.mph);
  snprintf(buf, n, heading ? "%s %s" : "%s", speed, compassWord(m.course_deg));
}

// ---- GPS ----

static void renderGps(DisplayDriver& d, const LocationModel& m) {
  static const char* const POWER[] = { "", "Off", "Switch off", "On", "Active", "Asleep" };   // by GpsPower
  char buf[24], right[8];

  bool one_fix = m.power >= GPS_ON && !m.enabled;   // on for that only, so the period does not count
  strcpy(buf, "GPS");
  if (!one_fix && (m.power == GPS_ACTIVE || m.power == GPS_ASLEEP)) {
    unsigned long min = m.period_s / 60 + (m.period_s % 60 != 0);
    if (min < 100) snprintf(buf, sizeof(buf), "GPS every %lum", min);
    else snprintf(buf, sizeof(buf), "GPS every %luh", min < 99 * 60 ? (min + 30) / 60 : 99);
  }
  drawHeader(d, buf, one_fix ? "One fix" : POWER[m.power]);

  if (m.power == GPS_MISSING) {
    drawCentered(d, rowY(1), "Can't access GPS");
    drawCentered(d, rowY(3), HINT);
    return;
  }

  if (m.fix) {
    strcpy(buf, "Fix OK");
  } else if (m.has_position) {
    char age[4];
    formatAge(age, sizeof(age), m.fix_age_s);
    snprintf(buf, sizeof(buf), "Fix %s ago", age);
  } else {
    strcpy(buf, "No fix yet");
  }
  right[0] = 0;
  if (m.fix) formatSatellites(right, sizeof(right), m);
  drawSplitText(d, TEXT_X, rowY(0), 126, buf, right);

  if (m.has_position) {
    formatPosition(buf, sizeof(buf), m.at);
    drawText(d, rowY(1), buf);
    char alt[8];
    formatFeet(alt, sizeof(alt), m.altitude_ft);
    snprintf(buf, sizeof(buf), "Alt %s", alt);
    drawText(d, rowY(2), buf);
  }

  if (m.fix && isMoving(m.mph)) {
    formatMotion(buf, sizeof(buf), m);
    drawText(d, rowY(3), buf);
  } else if (m.hw_switch_off && m.has_position) {
    drawCentered(d, rowY(3), SWITCH_OFF);
  } else {
    if (m.hw_switch_off) drawCentered(d, rowY(1), SWITCH_OFF);
    drawCentered(d, rowY(3), HINT);
  }
}

// ---- Navigation ----

static bool hasWaypoint(const LocationModel& m) { return m.waypoint && m.waypoint[0]; }

static int roundToInt(float v) { return (int)lroundf(v); }

static void drawRose(DisplayDriver& d, const LocationModel& m) {
  static const struct { char text[2]; int8_t dx, dy; } LETTERS[] = {
    { "N", 0, -ROSE_R }, { "E", ROSE_R, 0 }, { "S", 0, ROSE_R }, { "W", -ROSE_R, 0 } };
  for (auto& l : LETTERS) {
    d.setCursor(ROSE_X + l.dx - 2, ROSE_Y + l.dy - 3);
    d.print(l.text);
  }
  // The other compass points, those halfway bigger
  static const float DEG = 3.14159265f / 180.0f;
  for (int i = 0; i < 16; i++) {
    if (i % 4 == 0) continue;
    int x = ROSE_X + roundToInt(ROSE_R * sinf(i * 22.5f * DEG));
    int y = ROSE_Y - roundToInt(ROSE_R * cosf(i * 22.5f * DEG));
    if (i % 2) d.fillRect(x, y, 1, 1);
    else d.fillRect(x - (x < ROSE_X), y - (y < ROSE_Y), 2, 2);
  }

  if (m.fix && m.has_course && isMoving(m.mph)) {
    // An arrowhead with a notch at the back
    const float r = hasWaypoint(m) ? ARROW_WAYPOINT_R : ARROW_R;
    const int box = (int)r;
    float s = sinf(m.course_deg * DEG), c = cosf(m.course_deg * DEG);
    for (int y = -box; y <= box; y++) {
      for (int x = -box; x <= box; x++) {
        float ahead = x * s - y * c, aside = fabsf(x * c + y * s);
        if (aside <= (r - ahead) * 0.42f + 0.3f && ahead >= -0.3f * r - aside * 0.9f && x * x + y * y <= r * r) {
          d.fillRect(ROSE_X + x, ROSE_Y + y, 1, 1);
        }
      }
    }
  } else {   // the course is noise, or old
    d.fillRect(ROSE_X - 1, ROSE_Y - 1, 3, 3);
  }

  if (hasWaypoint(m)) {
    int x = ROSE_X + roundToInt(WAYPOINT_R * sinf(m.waypoint_deg * DEG));
    int y = ROSE_Y - roundToInt(WAYPOINT_R * cosf(m.waypoint_deg * DEG));
    d.fillRect(x - 1, y - 2, 3, 1);
    d.fillRect(x - 1, y + 2, 3, 1);
    d.fillRect(x - 2, y - 1, 1, 3);
    d.fillRect(x + 2, y - 1, 1, 3);
  }
}

// Without a fix: the way to the waypoint from the last position, or what we are waiting for
static void renderNavOld(DisplayDriver& d, const LocationModel& m, const char* title) {
  char buf[24], age[4];
  drawHeader(d, title, NULL);
  formatAge(age, sizeof(age), m.fix_age_s);
  if (hasWaypoint(m) && m.has_position) {
    // 14 characters fit beside the compass. By GpsPower:
    static const char* const STATUS[] = { "", "GPS is off", "GPS switch off", "No fix now", "No fix now", "GPS is asleep" };
    char distance[12];
    formatDistance(distance, sizeof(distance), m.waypoint_miles);
    snprintf(buf, sizeof(buf), "%s %s", distance, compassWord(m.waypoint_deg));
    drawText(d, rowY(0), buf);
    snprintf(buf, sizeof(buf), "Fix %s ago", age);
    drawText(d, rowY(1), buf);
    drawText(d, rowY(2), STATUS[m.power]);
    drawText(d, rowY(3), "Press: actions");
    drawRose(d, m);
    return;
  }
  static const char* const STATUS[] = {   // by GpsPower
    "Can't access GPS", "GPS is off", SWITCH_OFF, "Waiting for fix...", "Waiting for fix...", "GPS is asleep" };
  drawCentered(d, rowY(0) + 2, STATUS[m.power]);
  if (m.has_position) {
    snprintf(buf, sizeof(buf), "Last fix %s ago", age);
    drawCentered(d, rowY(1) + 4, buf);
  }
  drawCentered(d, rowY(3), HINT);
}

static void renderNav(DisplayDriver& d, const LocationModel& m) {
  char title[40], buf[24], value[12];
  bool waypoint = hasWaypoint(m);
  if (waypoint) snprintf(title, sizeof(title), "To %s", m.waypoint);
  else strcpy(title, "Navigation");

  if (!m.fix) {
    renderNavOld(d, m, title);
    return;
  }

  formatSatellites(value, sizeof(value), m);
  drawHeader(d, title, value);

  // Five lines only fit closer together. The last one must do without descenders.
  int y = LIST_Y;
  int step = waypoint ? CHAR_H : LIST_ROW_H;
  if (waypoint) {
    char time[8];
    formatDistance(value, sizeof(value), m.waypoint_miles);
    float vmg = m.has_course && isMoving(m.mph) ? velocityMadeGood(m.mph, m.course_deg, m.waypoint_deg) : 0;
    float minutes = minutesToGo(m.waypoint_miles, vmg);
    formatMinutes(time, sizeof(time), minutes);
    // Not getting closer, or not moving: the direction is of more use then
    snprintf(buf, sizeof(buf), "%s %s", value, minutes < 0 ? compassWord(m.waypoint_deg) : time);
    drawText(d, y, buf);
    y += step;
  }
  formatMotion(buf, sizeof(buf), m);
  drawText(d, y, buf);
  y += step;

  formatSpeed(value, sizeof(value), m.max_mph);
  snprintf(buf, sizeof(buf), "Max %s", value);
  drawText(d, y, buf);
  y += step;

  formatDistance(value, sizeof(value), m.trip_miles);
  snprintf(buf, sizeof(buf), "Trip %s", value);
  drawText(d, y, buf);
  y += step;

  formatFeet(value, sizeof(value), m.altitude_ft);
  snprintf(buf, sizeof(buf), "Alt %s", value);
  drawText(d, y, buf);

  drawRose(d, m);
}

// ---- Actions ----

uint8_t locationActions(LocationPage page, const LocationModel& m, LocationAction* out) {
  uint8_t n = 0;
  if (m.power != GPS_MISSING) {   // in this order on both pages
    if (m.one_shot && (m.power == GPS_OFF || m.power == GPS_ASLEEP)) out[n++] = LOC_ACT_ONE_FIX;
    // What is saved decides, not that the GPS is on for a moment to take one fix
    bool on = m.enabled && m.power != GPS_OFF;
    if (!on) out[n++] = LOC_ACT_GPS_ON;
    else if (page == LOC_GPS || m.one_shot) out[n++] = LOC_ACT_GPS_OFF;
  }
  if (page == LOC_GPS) {
    out[n++] = LOC_ACT_OPEN_NAV;
    return n;
  }
  out[n++] = LOC_ACT_KEEP_ON;
  if (hasWaypoint(m)) out[n++] = LOC_ACT_CLEAR_WAYPOINT;
  out[n++] = LOC_ACT_RESET_TRIP;
  out[n++] = LOC_ACT_OPEN_GPS;
  return n;
}

static const char* actionLabel(LocationAction a) {
  switch (a) {
    case LOC_ACT_ONE_FIX:        return "Get one fix now";
    case LOC_ACT_GPS_ON:         return "Turn GPS on";
    case LOC_ACT_GPS_OFF:        return "Turn GPS off";
    case LOC_ACT_OPEN_NAV:       return "Navigation";
    case LOC_ACT_KEEP_ON:        return "Keep screen on";
    case LOC_ACT_CLEAR_WAYPOINT: return "Clear waypoint";
    case LOC_ACT_RESET_TRIP:     return "Reset trip";
    case LOC_ACT_OPEN_GPS:       return "GPS details";
  }
  return "";
}

struct Sheet {
  LocationAction actions[LOC_ACTIONS_MAX];
  const char* rows[LOC_ACTIONS_MAX];
  const char* values[LOC_ACTIONS_MAX];
  CardModel card;
};

static void buildSheet(Sheet& sheet, const LocationState& s, const LocationModel& m) {
  uint8_t n = locationActions(s.page, m, sheet.actions);
  for (uint8_t i = 0; i < n; i++) {
    sheet.rows[i] = actionLabel(sheet.actions[i]);
    sheet.values[i] = sheet.actions[i] != LOC_ACT_KEEP_ON ? NULL : m.keep_on ? "On" : "Off";
  }
  sheet.card = { s.page == LOC_GPS ? "GPS" : "Navigation", n, n, sheet.rows, sheet.values };
}

void locationOpen(LocationState& s, LocationPage page) {
  memset(&s, 0, sizeof(s));
  s.first = s.page = page;
}

static void openPage(LocationState& s, LocationPage page) {
  s.page = page;
  s.sheet = false;
}

static void openSheet(LocationState& s, const LocationModel& m) {
  s.sheet = true;
  s.card = {};
  s.shown_count = locationActions(s.page, m, s.shown);
}

bool locationSync(LocationState& s, const LocationModel& m) {
  if (!s.sheet) return true;
  LocationAction now[LOC_ACTIONS_MAX];
  uint8_t n = locationActions(s.page, m, now);
  if (n == s.shown_count && memcmp(now, s.shown, n * sizeof(now[0])) == 0) return true;

  // Stay on the selected action if it is still there
  for (uint8_t i = 0; i < n; i++) {
    if (s.card.sel < s.shown_count && now[i] == s.shown[s.card.sel]) {
      s.card.sel = i;
      break;
    }
  }
  s.shown_count = n;
  memcpy(s.shown, now, n * sizeof(now[0]));
  return false;
}

void renderLocation(DisplayDriver& d, const LocationState& s, const LocationModel& m) {
  if (s.sheet) {
    Sheet sheet;
    buildSheet(sheet, s, m);
    renderCard(d, s.card, sheet.card);
    if (s.confirming) drawConfirm(d, s.confirm);
  } else if (s.page == LOC_GPS) {
    renderGps(d, m);
  } else {
    renderNav(d, m);
  }
}

static LocationResult perform(LocationState& s, LocationAction a) {
  switch (a) {
    case LOC_ACT_OPEN_NAV:
      openPage(s, LOC_NAV);
      return LOC_NONE;
    case LOC_ACT_OPEN_GPS:
      openPage(s, LOC_GPS);
      return LOC_NONE;
    case LOC_ACT_RESET_TRIP:
      s.confirm = { "Reset trip?", false };
      s.confirming = true;
      return LOC_NONE;
    case LOC_ACT_KEEP_ON:         // stays open: the row shows the new state
      return LOC_TOGGLE_KEEP_ON;
    case LOC_ACT_CLEAR_WAYPOINT:
      s.sheet = false;
      return LOC_CLEAR_WAYPOINT;
    case LOC_ACT_ONE_FIX:
      s.sheet = false;
      return LOC_ONE_FIX;
    case LOC_ACT_GPS_ON:
      s.sheet = false;
      return LOC_GPS_ON;
    case LOC_ACT_GPS_OFF:
      s.sheet = false;
      return LOC_GPS_OFF;
  }
  return LOC_NONE;
}

LocationResult locationKey(LocationState& s, const LocationModel& m, char key) {
  if (s.confirming) {
    ConfirmResult r = confirmKey(s.confirm, key);
    if (r == CONFIRM_NONE) return LOC_NONE;
    s.confirming = false;
    if (r == CONFIRM_NO) return LOC_NONE;
    s.sheet = false;
    return LOC_RESET_TRIP;
  }
  if (s.sheet) {
    bool same = locationSync(s, m);
    Sheet sheet;
    buildSheet(sheet, s, m);
    CardResult r = cardKey(s.card, sheet.card, key);
    if (r == CARD_EXIT) s.sheet = false;
    if (!same) return LOC_CHANGED;
    return r == CARD_ACTION ? perform(s, sheet.actions[s.card.sel]) : LOC_NONE;
  }
  switch ((uint8_t)key) {
    case KEY_ENTER:
    case KEY_UP:
    case KEY_DOWN:
    case KEY_LEFT:
    case KEY_RIGHT:
      openSheet(s, m);
      break;
    case KEY_CANCEL:
      if (s.page == s.first) return LOC_EXIT;
      s.page = s.first;
      break;
  }
  return LOC_NONE;
}
