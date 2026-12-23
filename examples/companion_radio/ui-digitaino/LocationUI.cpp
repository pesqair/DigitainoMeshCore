#include "UITask.h"

#if ENV_INCLUDE_GPS == 1

#include <helpers/TxtDataHelpers.h>
#include "../MyMesh.h"
#include "LocationUI.h"
#include "target.h"

static const int ALERT_MS = 800;
static const unsigned long SAMPLE_MS = 1000;   // the GPS reports once a second
static const uint32_t FIX_CURRENT_S = 3;       // so this many reports may be missing

LocationScreen::LocationScreen(UITask* task) : _task(task), _has_waypoint(false), _waypoint_at(), _trip(),
    _next_sample(0) {
  _waypoint[0] = 0;
  reset();
}

// Keeps the waypoint and the trip
void LocationScreen::reset() {
  locationOpen(_state, LOC_GPS);
  _from_nodes = false;
  _keep_on = false;
}

void LocationScreen::open(LocationPage page) {
  reset();
  locationOpen(_state, page);
  _task->guardEnter();
}

void LocationScreen::navigate(float lat, float lon, const char* name) {
  open(LOC_NAV);
  _from_nodes = true;
  _waypoint_at = geoPoint(lat, lon);
  StrHelper::strncpy(_waypoint, name, sizeof(_waypoint));
  _has_waypoint = true;
}

void LocationScreen::leave() {
  bool to_nodes = _from_nodes;
  reset();
  if (to_nodes) _task->backToNodes();
  else _task->closePage();
}

// ---- GPS ----

static GpsPower gpsPower(UITask* task, LocationProvider* gps) {
  if (gps == NULL || !task->hasGPS()) return GPS_MISSING;
  if (!task->getGPSState()) return GPS_OFF;
  if (gps->hasHardwareEnableState() && !gps->isHardwareEnabled()) return GPS_SWITCHED_OFF;
  if (gps->getGpsPeriod() == 0) return GPS_ON;
  return gps->isActive() ? GPS_ACTIVE : GPS_ASLEEP;
}

// Position, altitude and satellites are those of the last fix that was saved. isValid() does not
// tell how old that is: a 2D fix does not replace a 3D one for minutes, and when the GPS falls
// silent the parser holds on to what it saw last.
static bool hasFix(GpsPower power, LocationProvider* gps) {
  return (power == GPS_ON || power == GPS_ACTIVE) && gps->isValid() && gps->getLastFix().valid
      && gps->getLastFixAge() <= FIX_CURRENT_S;
}

LocationModel LocationScreen::model(char* name, size_t n, DisplayDriver* display) const {
  LocationProvider* gps = sensors.getLocationProvider();
  LocationModel m = {};
  m.power = gpsPower(_task, gps);
  m.enabled = the_mesh.getNodePrefs()->gps_enabled;
  m.one_shot = the_mesh.getNodePrefs()->ui_gps_action == 1;
  m.max_mph = _trip.max_mph;
  m.trip_miles = _trip.miles;
  m.keep_on = _keep_on;
  if (_has_waypoint) {
    if (display) display->translateUTF8ToBlocks(name, _waypoint, n);
    else StrHelper::strncpy(name, _waypoint, n);
    if (name[0] == 0) StrHelper::strncpy(name, "?", n);   // no name does not mean no waypoint
    m.waypoint = name;
  }
  if (m.power == GPS_MISSING) return m;

  m.hw_switch_off = gps->hasHardwareEnableState() && !gps->isHardwareEnabled();
  m.period_s = gps->getGpsPeriod();
  m.fix = hasFix(m.power, gps);
  m.has_position = gps->getLastFix().valid;
  m.fix_age_s = gps->getLastFixAge();
  if (m.has_position) {
    m.at = { (int32_t)gps->getLatitude(), (int32_t)gps->getLongitude() };
    m.altitude_ft = gps->getAltitude() / 1000.0f * 3.28084f;
    if (_has_waypoint) {
      m.waypoint_miles = distanceMiles(m.at, _waypoint_at);
      m.waypoint_deg = bearingDegrees(m.at, _waypoint_at);
    }
  }
  if (m.fix) {
    m.satellites = constrain(gps->satellitesCount(), 0L, 99L);
    m.mph = mphFromMilliknots(gps->getSpeed());
    m.has_course = courseDegrees(gps->getCourse(), m.course_deg);
  }
  return m;
}

void LocationScreen::track() {
  if ((long)(millis() - _next_sample) < 0) return;
  _next_sample = millis() + SAMPLE_MS;

  LocationProvider* gps = sensors.getLocationProvider();
  if (!hasFix(gpsPower(_task, gps), gps)) return;
  LocationProvider::LastFix fix = gps->getLastFix();
  tripSample(_trip, { (int32_t)fix.latitude, (int32_t)fix.longitude }, fix.acquiredAt, mphFromMilliknots(gps->getSpeed()));
}

// Also under the page's actions, but never from another page: poll() is not called then
void LocationScreen::poll() {
  if (_keep_on && _state.page == LOC_NAV) _task->extendAutoOff();
}

// ---- Drawing and keys ----

int LocationScreen::render(DisplayDriver& display) {
  char name[sizeof(_waypoint)];
  LocationModel m = model(name, sizeof(name), &display);
  // Both pages say themselves what the GPS does and how fast we go
  bool fast = _task->drawStatusBar(display, STATUS_NO_GPS | STATUS_NO_SPEED);
  if (!locationSync(_state, m)) _task->guardEnter();
  renderLocation(display, _state, m);
  bool live = m.power == GPS_ON || m.power == GPS_ACTIVE;
  bool seconds = m.has_position && m.fix_age_s < 60;
  return fast || live || seconds ? 1000 : 5000;
}

bool LocationScreen::handleInput(char c) {
  char name[sizeof(_waypoint)];
  LocationState before = _state;
  LocationResult r = locationKey(_state, model(name, sizeof(name), NULL), c);
  if (_state.page != before.page || _state.sheet != before.sheet || _state.confirming != before.confirming) _task->guardEnter();

  switch (r) {
    case LOC_NONE:
      break;
    case LOC_CHANGED:
      _task->guardEnter();
      break;
    case LOC_EXIT:
      leave();
      break;
    case LOC_ONE_FIX:
      if (_task->triggerGPS()) _task->showAlert("Getting a fix...", ALERT_MS);
      else _task->showAlert("GPS switch is off", 1200);
      break;
    case LOC_GPS_ON:
    case LOC_GPS_OFF:
      _task->setGPS(r == LOC_GPS_ON);
      break;
    case LOC_TOGGLE_KEEP_ON:
      _keep_on = !_keep_on;
      break;
    case LOC_CLEAR_WAYPOINT:
      _has_waypoint = false;
      _task->showAlert("Waypoint cleared", ALERT_MS);
      break;
    case LOC_RESET_TRIP:
      _trip = {};
      _task->showAlert("Trip reset", ALERT_MS);
      break;
  }
  return true;
}

#endif
