#include "GeoMath.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static const float DEG = 3.14159265f / 180.0f;
static const float EARTH_RADIUS_MI = 3958.8f;

static const float TRIP_MIN_STEP_MI = 10 / 1609.344f;
static const uint32_t TRIP_IN_A_ROW_MS = 3000;   // samples further apart do not confirm each other
static const float TRIP_MAX_MPH = 200;

// The formatters turn floats into integers, which is undefined for what does not fit
static float clampf(float v, float lo, float hi) {
  if (!(v > lo)) return lo;   // also for NaN
  return v < hi ? v : hi;
}

static int32_t microdegrees(float deg, float limit) {
  // The whole degrees apart: a float has not enough digits for all of it
  deg = clampf(deg, -limit, limit);
  int32_t whole = (int32_t)deg;
  return whole * 1000000 + (int32_t)lroundf((deg - (float)whole) * 1000000.0f);
}

GeoPoint geoPoint(float lat_deg, float lon_deg) {
  return { microdegrees(lat_deg, 90), microdegrees(lon_deg, 180) };
}

float mphFromMilliknots(long milliknots) {
  return milliknots > 0 ? milliknots / 1000.0f * 1.15078f : 0;
}

bool isMoving(float mph) { return mph > 2.0f; }

bool courseDegrees(long millidegrees, float& deg) {
  if (millidegrees < 0 || millidegrees > 360000) return false;
  deg = (millidegrees % 360000) / 1000.0f;
  return true;
}

// The shorter way around
static float deltaLon(GeoPoint from, GeoPoint to) {
  int64_t d = (int64_t)to.lon - from.lon;
  if (d > 180000000) d -= 360000000;
  else if (d < -180000000) d += 360000000;
  return (float)d / 1000000.0f * DEG;
}

static float deltaLat(GeoPoint from, GeoPoint to) {
  return (float)((int64_t)to.lat - from.lat) / 1000000.0f * DEG;
}

float distanceMiles(GeoPoint from, GeoPoint to) {
  float sin_lat = sinf(deltaLat(from, to) / 2);
  float sin_lon = sinf(deltaLon(from, to) / 2);
  float a = sin_lat * sin_lat + cosf(from.lat / 1000000.0f * DEG) * cosf(to.lat / 1000000.0f * DEG) * sin_lon * sin_lon;
  a = clampf(a, 0, 1);
  return 2 * EARTH_RADIUS_MI * atan2f(sqrtf(a), sqrtf(1 - a));
}

float bearingDegrees(GeoPoint from, GeoPoint to) {
  float dlon = deltaLon(from, to);
  float sin_from = sinf(from.lat / 1000000.0f * DEG), cos_to = cosf(to.lat / 1000000.0f * DEG);
  float half = sinf(dlon / 2);
  float east = sinf(dlon) * cos_to;
  // cos(from) sin(to) - sin(from) cos(to) cos(dlon), without subtracting two nearly equal
  // numbers when the points are close together
  float north = sinf(deltaLat(from, to)) + 2 * sin_from * cos_to * half * half;
  float deg = atan2f(east, north) / DEG;
  if (deg < 0) deg += 360;
  return deg < 360 ? deg : 0;
}

const char* compassWord(float deg) {
  static const char* const WORDS[16] = {
    "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"
  };
  return WORDS[(int)((clampf(deg, 0, 360) + 11.25f) / 22.5f) % 16];
}

float velocityMadeGood(float mph, float course_deg, float bearing_deg) {
  return mph * cosf((course_deg - bearing_deg) * DEG);
}

float minutesToGo(float miles, float vmg_mph) {
  return vmg_mph > 0.5f ? miles / vmg_mph * 60 : -1;
}

void tripSample(Trip& t, GeoPoint at, uint32_t ms, float mph) {
  bool moving = isMoving(mph);
  if (!t.started) {
    t.started = true;
    t.moving = moving;
    t.counted = t.last = at;
    t.last_ms = ms;
    return;
  }
  uint32_t elapsed = ms - t.last_ms;
  if (elapsed == 0) return;   // the same fix again
  bool glitch = distanceMiles(t.last, at) > TRIP_MAX_MPH * ((float)elapsed / 3600000.0f);
  bool confirmed = moving && t.moving && elapsed <= TRIP_IN_A_ROW_MS;
  t.last = at;
  t.last_ms = ms;
  t.moving = moving && !glitch;
  // Until the first movement there is nothing to catch up with: the first fixes are the worst
  if (glitch || (!t.moved && !moving)) t.counted = at;
  if (glitch || !confirmed) return;

  t.moved = true;
  if (mph > t.max_mph) t.max_mph = mph;
  float miles = distanceMiles(t.counted, at);
  if (miles >= TRIP_MIN_STEP_MI) {
    t.miles += miles;
    t.counted = at;
  }
}

void formatDistance(char* buf, size_t n, float miles) {
  miles = clampf(miles, 0, 99999);
  if (miles < 0.1f) snprintf(buf, n, "%dft", (int)(miles * 5280 + 0.5f));
  else snprintf(buf, n, miles < 9.995f ? "%.2fmi" : "%.1fmi", (double)miles);
}

void formatSpeed(char* buf, size_t n, float mph) {
  snprintf(buf, n, "%dmph", (int)(clampf(mph, 0, 999) + 0.5f));
}

void formatMinutes(char* buf, size_t n, float minutes) {
  if (minutes < 0) {
    snprintf(buf, n, "--");
    return;
  }
  int m = (int)(clampf(minutes, 0, 6000) + 0.5f);
  if (m == 0) snprintf(buf, n, "<1min");
  else if (m < 60) snprintf(buf, n, "%dmin", m);
  else if (m < 6000) snprintf(buf, n, "%dh%02dm", m / 60, m % 60);
  else snprintf(buf, n, "99h+");
}

void formatFeet(char* buf, size_t n, float feet) {
  snprintf(buf, n, "%ldft", lroundf(clampf(feet, -99999, 99999)));
}
