#pragma once

// Distances, bearings and the trip counter behind the Navigation page, and how they are
// written. Pure, and in float: that is what the FPU of the device can do.

#include <stddef.h>
#include <stdint.h>

// Positions are in microdegrees, as the GPS reports them. Differences are taken before
// anything is rounded to a float, which could not tell apart points closer than 3 ft.
struct GeoPoint {
  int32_t lat, lon;
};

GeoPoint geoPoint(float lat_deg, float lon_deg);

float mphFromMilliknots(long milliknots);   // LocationProvider::getSpeed(). 0 while it is not known
bool isMoving(float mph);                   // below this the course is noise
// LocationProvider::getCourse() in degrees. False if it is not known.
bool courseDegrees(long millidegrees, float& deg);

// Great circle
float distanceMiles(GeoPoint from, GeoPoint to);
float bearingDegrees(GeoPoint from, GeoPoint to);   // the initial one, 0..360. Same point: 0

const char* compassWord(float deg);         // "N", "NNE", ... of 16

// How fast the distance to something at `bearing` shrinks. Negative: moving away.
float velocityMadeGood(float mph, float course_deg, float bearing_deg);
// Minutes, or -1 if we are not (or hardly) getting closer
float minutesToGo(float miles, float vmg_mph);

// --- Trip ---

// Zero it to start again.
struct Trip {
  float miles, max_mph;
  bool started;             // there was a position
  bool moved;               // since the start
  bool moving;              // at the last sample
  GeoPoint counted;         // miles are counted to here
  GeoPoint last;            // the last sample
  uint32_t last_ms;
};

// Call with every new fix; ms: when it was received. Lying still, a GPS drifts and now and
// then reports some speed. So only two moving samples in a row count, and only once we are
// 10 m from where was counted last. After a gap that adds the straight line across it.
// A jump that would take more than 200 mph is not counted, and neither is the one back.
void tripSample(Trip& t, GeoPoint at, uint32_t ms, float mph);

// --- Formatters. No text is longer than the longest example. ---

void formatDistance(char* buf, size_t n, float miles);     // "527ft", "9.99mi", "12450.9mi"
void formatSpeed(char* buf, size_t n, float mph);          // "65mph", at most "999mph"
void formatMinutes(char* buf, size_t n, float minutes);    // "<1min", "59min", "12h05m", "99h+", "--" for -1
void formatFeet(char* buf, size_t n, float feet);          // "-282ft", at most "99999ft"
