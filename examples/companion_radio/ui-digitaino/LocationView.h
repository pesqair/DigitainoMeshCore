#pragma once

// The two pages of the Location section, GPS and Navigation, with the actions that Enter
// opens on each. Pure: the caller fills a LocationModel for each call, only LocationState
// lives between calls.

#include "Card.h"
#include "GeoMath.h"

enum LocationPage : uint8_t { LOC_GPS, LOC_NAV };

enum GpsPower : uint8_t {
  GPS_MISSING,       // no GPS to talk to
  GPS_OFF,
  GPS_SWITCHED_OFF,  // on, if it were not for the hardware switch
  GPS_ON,
  GPS_ACTIVE,        // takes a fix from time to time: doing that now
  GPS_ASLEEP,        // the same, waiting for the next one
};

struct LocationModel {
  GpsPower power;
  bool hw_switch_off;       // the board has a switch for the GPS, and it is off
  uint32_t period_s;        // of GPS_ACTIVE and GPS_ASLEEP
  bool enabled;             // as saved. Not, but GPS_ON or GPS_ACTIVE: until it has taken one fix
  bool one_shot;            // offer to take a single fix

  bool fix;                 // right now
  bool has_position;        // now or earlier: the position, altitude and waypoint are from then
  uint32_t fix_age_s;       // if it was earlier
  uint8_t satellites;       // only with a fix
  GeoPoint at;
  float altitude_ft;

  // Only with a fix
  float mph;
  bool has_course;
  float course_deg;

  const char* waypoint;     // NULL or empty: none. In the display's character set
  float waypoint_miles, waypoint_deg;   // only with a position

  float max_mph, trip_miles;
  bool keep_on;             // the screen, while Navigation is shown
};

enum LocationAction : uint8_t {
  LOC_ACT_ONE_FIX,
  LOC_ACT_GPS_ON,
  LOC_ACT_GPS_OFF,
  LOC_ACT_OPEN_NAV,
  LOC_ACT_KEEP_ON,
  LOC_ACT_CLEAR_WAYPOINT,
  LOC_ACT_RESET_TRIP,
  LOC_ACT_OPEN_GPS,
};
static const uint8_t LOC_ACTIONS_MAX = 6;

struct LocationState {
  LocationPage first;       // Back from this one leaves the section
  LocationPage page;
  bool sheet;               // the actions are open
  bool confirming;          // over the sheet
  CardState card;
  uikit::ConfirmState confirm;
  LocationAction shown[LOC_ACTIONS_MAX];   // as last drawn
  uint8_t shown_count;
};

enum LocationResult : uint8_t {
  LOC_NONE,
  LOC_CHANGED,              // Nothing was done: the actions are not the ones that were on screen.
                            // Ignore Enter for a moment, as after locationSync().
  LOC_EXIT,
  LOC_ONE_FIX,
  LOC_GPS_ON,
  LOC_GPS_OFF,
  LOC_TOGGLE_KEEP_ON,
  LOC_CLEAR_WAYPOINT,
  LOC_RESET_TRIP,           // confirmed
};

void locationOpen(LocationState& s, LocationPage page);
// Call before drawing: the actions depend on what the GPS does. False if they are not the
// ones that were on screen; ignore Enter for a moment then.
bool locationSync(LocationState& s, const LocationModel& m);
// Draws only y >= 14; the caller draws the status bar.
void renderLocation(DisplayDriver& d, const LocationState& s, const LocationModel& m);
// Enter opens the actions of a page, and so does every direction: nothing else on a page takes
// a key. Pages, sheet and question are changed here, everything else is for the caller to do.
LocationResult locationKey(LocationState& s, const LocationModel& m, char key);

// Fills `out` (room for LOC_ACTIONS_MAX) and returns how many there are.
uint8_t locationActions(LocationPage page, const LocationModel& m, LocationAction* out);
void formatPosition(char* buf, size_t n, GeoPoint p);   // "-89.12345 -179.12345", at most 20 characters
