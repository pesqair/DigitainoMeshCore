// The Location section: the math of the Navigation page, and the two pages with their
// actions. main() is in test_ui_snapshots.cpp.

#include <math.h>
#include <random>
#include <string>
#include <vector>
#include "GeoMath.h"
#include "LocationView.h"
#include "Snapshot.h"

using namespace uikit;

// ---- Math ----

static const GeoPoint NEW_YORK = { 40712800, -74006000 }, LONDON = { 51507400, -127800 };
static const GeoPoint HERE = { 40712780, -74005970 };

static GeoPoint moved(GeoPoint p, int32_t dlat, int32_t dlon) { return { p.lat + dlat, p.lon + dlon }; }

TEST(Geo, Distance) {
  EXPECT_NEAR(3461.4, distanceMiles(NEW_YORK, LONDON), 1.5);
  EXPECT_NEAR(3461.4, distanceMiles(LONDON, NEW_YORK), 1.5);
  EXPECT_NEAR(69.09, distanceMiles({ 0, 0 }, { 1000000, 0 }), 0.02);
  EXPECT_NEAR(69.09, distanceMiles({ 0, 0 }, { 0, 1000000 }), 0.02);
  EXPECT_NEAR(34.55, distanceMiles({ 60000000, 0 }, { 60000000, 1000000 }), 0.02);
  EXPECT_EQ(0, distanceMiles(HERE, HERE));
  // Across the 180 degree meridian, the short way
  EXPECT_NEAR(13.82, distanceMiles({ 0, 179900000 }, { 0, -179900000 }), 0.01);
  EXPECT_NEAR(13.82, distanceMiles({ 0, -179900000 }, { 0, 179900000 }), 0.01);
  // At a pole every longitude is the same place
  EXPECT_NEAR(0, distanceMiles({ 90000000, 0 }, { 90000000, 120000000 }), 0.01);
  EXPECT_NEAR(138.2, distanceMiles({ 89000000, 0 }, { 89000000, 180000000 }), 0.1);
  // The other side of the earth: half its circumference
  EXPECT_NEAR(12436.9, distanceMiles({ 90000000, 0 }, { -90000000, 0 }), 3);
  EXPECT_NEAR(12436.9, distanceMiles({ 0, 0 }, { 0, 180000000 }), 3);
  EXPECT_NEAR(12436.9, distanceMiles({ 45000000, 10000000 }, { -45000000, -170000000 }), 3);
}

TEST(Geo, ShortDistancesAreExact) {
  // 0.00001 degrees of latitude are 3.65 ft anywhere on earth
  for (int32_t lat : { 0, 40712780, -33868820, 78000000 }) {
    for (int step : { 1, 10, 100 }) {
      EXPECT_NEAR(3.6483 * step, 5280 * distanceMiles({ lat, 151209300 }, { lat + 10 * step, 151209300 }), 0.01 * step) << lat;
    }
  }
}

TEST(Geo, Bearing) {
  EXPECT_NEAR(51.2, bearingDegrees(NEW_YORK, LONDON), 0.1);
  EXPECT_NEAR(288.3, bearingDegrees(LONDON, NEW_YORK), 0.1);
  EXPECT_NEAR(90, bearingDegrees({ 0, 179900000 }, { 0, -179900000 }), 0.01);
  EXPECT_NEAR(270, bearingDegrees({ 0, -179900000 }, { 0, 179900000 }), 0.01);
  EXPECT_NEAR(180, bearingDegrees({ 90000000, 0 }, { 0, 0 }), 0.01);     // from the pole everything is south
  EXPECT_NEAR(0, bearingDegrees({ 10000000, 50000000 }, { 90000000, 50000000 }), 0.01);
  EXPECT_EQ(0, bearingDegrees(HERE, HERE));
  // Also for something 30 ft away
  const struct { int32_t dlat, dlon; float deg; } near[] = {
    { 100, 0, 0 }, { 0, 100, 90 }, { -100, 0, 180 }, { 0, -100, 270 }, { 100, 132, 45.01f }, { -100, -132, 225.01f } };
  for (auto& c : near) {
    float off = fabsf(bearingDegrees(HERE, moved(HERE, c.dlat, c.dlon)) - c.deg);
    EXPECT_LT(off > 180 ? 360 - off : off, 0.1) << c.dlat << "," << c.dlon;
  }
}

TEST(Geo, BearingIsAlwaysInRange) {
  for (int32_t lat = -90000000; lat <= 90000000; lat += 15000000)
    for (int32_t lon = -180000000; lon <= 180000000; lon += 7500000)
      for (int32_t lat0 : { -90000000, -1, 0, 40712780, 90000000 }) {
        float b = bearingDegrees({ lat0, -74005970 }, { lat, lon }), d = distanceMiles({ lat0, -74005970 }, { lat, lon });
        ASSERT_TRUE(b >= 0 && b < 360) << b;
        ASSERT_TRUE(d >= 0 && d < 12440) << d;
      }
}

TEST(Geo, PointFromFloats) {
  GeoPoint p = geoPoint(-33.86882f, 151.2093f);
  EXPECT_NEAR(-33868820, p.lat, 4);
  EXPECT_NEAR(151209300, p.lon, 8);
  p = geoPoint(1000, NAN);
  EXPECT_EQ(90000000, p.lat);
  EXPECT_EQ(-180000000, p.lon);
}

TEST(Geo, CompassWords) {
  static const char* const words[] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
  for (int i = 0; i < 16; i++) {
    EXPECT_STREQ(words[i], compassWord(i * 22.5f));
    EXPECT_STREQ(words[i], compassWord(i * 22.5f + 11.2f));
    EXPECT_STREQ(words[(i + 1) % 16], compassWord(i * 22.5f + 11.3f));
  }
  EXPECT_STREQ("N", compassWord(359.999f));
  EXPECT_STREQ("N", compassWord(360));
  for (float bad : { -1.0f, 1e30f, -1e30f, NAN }) EXPECT_NE(nullptr, compassWord(bad));
}

TEST(Geo, SpeedAndCourseFromTheGps) {
  EXPECT_NEAR(11.5078, mphFromMilliknots(10000), 0.001);
  EXPECT_EQ(0, mphFromMilliknots(0));
  EXPECT_EQ(0, mphFromMilliknots(INT32_MIN));   // not known yet
  float deg = -1;
  EXPECT_TRUE(courseDegrees(90500, deg));
  EXPECT_FLOAT_EQ(90.5f, deg);
  EXPECT_TRUE(courseDegrees(360000, deg));
  EXPECT_EQ(0, deg);
  EXPECT_FALSE(courseDegrees(INT32_MIN, deg));
  EXPECT_FALSE(courseDegrees(360001, deg));
  EXPECT_FALSE(isMoving(2));
  EXPECT_TRUE(isMoving(2.1f));
}

TEST(Geo, TimeToGo) {
  EXPECT_NEAR(60, velocityMadeGood(60, 90, 90), 0.001);
  EXPECT_NEAR(30, velocityMadeGood(60, 30, 330), 0.001);   // 60 degrees off, across north
  EXPECT_NEAR(0, velocityMadeGood(60, 0, 90), 0.001);
  EXPECT_NEAR(-60, velocityMadeGood(60, 270, 90), 0.001);
  EXPECT_NEAR(10, minutesToGo(10, 60), 0.001);
  EXPECT_EQ(0, minutesToGo(0, 60));
  EXPECT_EQ(-1, minutesToGo(10, 0));
  EXPECT_EQ(-1, minutesToGo(10, 0.5f));
  EXPECT_EQ(-1, minutesToGo(10, -60));
}

// ---- Trip ----

static const double M_PER_UDEG = 0.111195;   // of latitude

// A GPS that reports once a second, and what the trip makes of it. Meters from HERE.
struct Gps {
  Trip trip = {};
  uint32_t ms = 1000;
  std::mt19937 rng{ 1 };
  double noise(double sigma) { return std::normal_distribution<double>(0, sigma)(rng); }
  static GeoPoint at(double north, double east) {
    return moved(HERE, (int32_t)lround(north / M_PER_UDEG), (int32_t)lround(east / M_PER_UDEG / cos(40.71278 * M_PI / 180)));
  }
  void fix(double north, double east, double mph, uint32_t after = 1000) {
    ms += after;
    tripSample(trip, at(north, east), ms, (float)mph);
  }
  double meters() const { return trip.miles * 1609.344; }
};

static const double MPS = 0.44704;   // of 1 mph

TEST(Trip, OneMovingSampleCountsNothing) {
  Gps g;
  g.fix(0, 0, 0);
  g.fix(60, 0, 40);
  EXPECT_EQ(0, g.trip.miles);
  EXPECT_EQ(0, g.trip.max_mph);
  g.fix(60, 0, 0);
  g.fix(80, 0, 2);            // not above 2 mph
  g.fix(80, 0, 50, 4000);     // and these two are too far apart
  g.fix(80, 0, 50, 4000);
  EXPECT_EQ(0, g.trip.miles);
  EXPECT_EQ(0, g.trip.max_mph);
  g.fix(100, 0, 30);          // the second in a row, for both
  EXPECT_NEAR(20, g.meters(), 0.2);   // it lay still at 80
  EXPECT_EQ(30, g.trip.max_mph);
}

TEST(Trip, StepsOfTenMeters) {
  Gps g;
  g.fix(0, 0, 5);
  g.fix(5, 0, 5);
  g.fix(9.8, 0, 5);
  EXPECT_EQ(0, g.trip.miles);
  g.fix(10.2, 0, 5);          // measured from where was counted last, not from the last sample
  EXPECT_NEAR(10.2, g.meters(), 0.1);
  g.fix(19, 0, 5);
  EXPECT_NEAR(10.2, g.meters(), 0.1);
}

TEST(Trip, TheSameFixTwice) {
  Gps g;
  g.fix(0, 0, 0);
  g.fix(20, 0, 30);
  for (int i = 0; i < 5; i++) g.fix(20, 0, 30, 0);
  EXPECT_EQ(0, g.trip.miles);   // does not confirm itself
}

// Parked after a drive. The position wanders around by 5 m within minutes, plus jitter. The
// speed is noise as well: once in 200 samples it looks like walking, and `bursts` times a day
// it does so for 5 seconds.
static void restForADay(Gps& g, int bursts) {
  for (int i = 0; i < 60; i++) g.fix(i * 20 - 1180, 0, 45);
  g.trip.miles = g.trip.max_mph = 0;
  double n = 0, e = 0;
  const double keep = exp(-1 / 600.0), push = 5 * sqrt(1 - keep * keep);
  for (int i = 0; i < 86400; i++) {
    n = n * keep + g.noise(push);
    e = e * keep + g.noise(push);
    bool walking = g.rng() % 200 == 0 || (bursts && i % (86400 / bursts) < 5);
    g.fix(n + g.noise(1), e + g.noise(1), walking ? 2 + fabs(g.noise(1)) : fabs(g.noise(0.4)));
  }
  printf("a day at rest, %d bursts: %.0f m, max %.1f mph\n", bursts, g.meters(), g.trip.max_mph);
}

TEST(Trip, ADayAtRest) {
  Gps calm, nervous;
  restForADay(calm, 0);
  EXPECT_LT(calm.meters(), 100);
  EXPECT_LT(calm.trip.max_mph, 6);
  restForADay(nervous, 24);
  EXPECT_LT(nervous.meters(), 400);
}

TEST(Trip, ASteadyDrive) {   // 30 minutes at 45 mph on a winding road, 3 m of noise
  Gps g;
  double n = 0, e = 0, driven = 0;
  for (int i = 0; i < 1800; i++) {
    double heading = 0.8 * sin(i / 40.0), step = 45 * MPS;
    n += step * cos(heading);
    e += step * sin(heading);
    driven += step;
    g.fix(n + g.noise(3), e + g.noise(3), 45 + g.noise(0.5));
  }
  printf("a drive of %.0f m: %.0f m\n", driven, g.meters());
  EXPECT_NEAR(driven, g.meters(), driven * 0.03);
}

TEST(Trip, AWalk) {   // an hour at 3 mph
  Gps g;
  double n = 0;
  for (int i = 0; i < 3600; i++) g.fix((n += 3 * MPS) + g.noise(1), g.noise(1), 3 + g.noise(0.3));
  printf("a walk of %.0f m: %.0f m\n", n, g.meters());
  EXPECT_NEAR(n, g.meters(), n * 0.05);
}

TEST(Trip, CatchesUpAfterAGap) {
  Gps g;
  double n = 0;
  for (int i = 0; i < 60; i++) g.fix(n += 60 * MPS, 0, 60);
  double before = g.meters();
  n += 180 * 60 * MPS;   // 3 minutes, 3 miles
  g.fix(n, 0, 60, 180000);
  EXPECT_NEAR(before, g.meters(), 1);
  g.fix(n += 60 * MPS, 0, 60);
  EXPECT_NEAR(before + 181 * 60 * MPS, g.meters(), 5);
}

TEST(Trip, AGlitchIsNotCounted) {
  for (int length : { 1, 5 }) {          // samples that are 5 km off
    for (double speed : { 60.0, 0.0 }) {
      Gps g;
      double n = 0;
      for (int i = 0; i < 60; i++) g.fix(n += speed * MPS, 0, speed);
      double before = g.meters();
      for (int i = 0; i < length; i++) g.fix(n += speed * MPS, 5000, 199);
      for (int i = 0; i < 60; i++) g.fix(n += speed * MPS, 0, speed);
      // At most the few steps around the two jumps are lost, and what was driven off the road counts
      EXPECT_NEAR(before + (60 + length) * speed * MPS, g.meters(), 5 * speed * MPS + 1) << length << " " << speed;
      if (length == 1) EXPECT_LE(g.trip.max_mph, 60);
    }
  }
}

TEST(Trip, AGlitchAfterANightAtRest) {   // slow, if measured from what was counted last
  Gps g;
  for (int i = 0; i < 5; i++) g.fix(i * 20, 0, 45);
  double before = g.meters();
  for (int i = 0; i < 8 * 3600; i++) g.fix(80, 0, 0);
  g.fix(80, 0, 5);
  g.fix(80, 5000, 5);
  g.fix(80, 5000, 5);
  g.fix(80, 5000, 5);
  g.fix(80, 0, 5);
  g.fix(80, 0, 5);
  g.fix(80, 0, 5);
  EXPECT_NEAR(before, g.meters(), 1);
}

TEST(Trip, ClockWrap) {
  Gps g;
  g.ms = UINT32_MAX - 5000;
  for (int i = 0; i <= 10; i++) g.fix(i * 20, 0, 45);
  EXPECT_NEAR(200, g.meters(), 0.5);
}

typedef void (*FloatFormatter)(char*, size_t, float);

static std::string fmt(FloatFormatter f, float v) {
  char buf[32];
  f(buf, sizeof(buf), v);
  return buf;
}

TEST(Geo, Formatters) {
  const struct { float v; const char* out; } distances[] = {
    { 0, "0ft" }, { 0.01f, "53ft" }, { 0.0999f, "527ft" }, { 0.1f, "0.10mi" }, { 1.234f, "1.23mi" }, { 9.99f, "9.99mi" },
    { 9.996f, "10.0mi" }, { 12.34f, "12.3mi" }, { 1234.5f, "1234.5mi" }, { 12450.9f, "12450.9mi" }, { NAN, "0ft" } };
  for (auto& c : distances) EXPECT_EQ(c.out, fmt(formatDistance, c.v));
  const struct { float v; const char* out; } speeds[] = {
    { 0, "0mph" }, { 0.5f, "1mph" }, { 64.6f, "65mph" }, { 999, "999mph" }, { 1e30f, "999mph" }, { -5, "0mph" } };
  for (auto& c : speeds) EXPECT_EQ(c.out, fmt(formatSpeed, c.v));
  const struct { float v; const char* out; } times[] = {
    { -1, "--" }, { 0, "<1min" }, { 0.4f, "<1min" }, { 1, "1min" }, { 59.4f, "59min" }, { 59.6f, "1h00m" }, { 725, "12h05m" },
    { 5999, "99h59m" }, { 6000, "99h+" }, { 1e30f, "99h+" } };
  for (auto& c : times) EXPECT_EQ(c.out, fmt(formatMinutes, c.v));
  const struct { float v; const char* out; } feet[] = {
    { 0, "0ft" }, { -282.4f, "-282ft" }, { 29031.7f, "29032ft" }, { 1e30f, "99999ft" } };
  for (auto& c : feet) EXPECT_EQ(c.out, fmt(formatFeet, c.v));
}

TEST(Location, FormatPosition) {
  char buf[32];
  formatPosition(buf, sizeof(buf), HERE);
  EXPECT_STREQ("40.71278 -74.00597", buf);
  formatPosition(buf, sizeof(buf), { -89123456, -179123456 });
  EXPECT_STREQ("-89.12346 -179.12346", buf);
}

// ---- Pages ----

static LocationModel gps(GpsPower power) {
  LocationModel m = {};
  m.power = power;
  m.enabled = power >= GPS_SWITCHED_OFF;
  m.period_s = 600;
  m.waypoint = "";
  m.trip_miles = 12.34f;
  m.max_mph = 72;
  return m;
}

static LocationModel withFix(float mph = 0, float course = 0, GpsPower power = GPS_ON) {
  LocationModel m = gps(power);
  m.fix = m.has_position = true;
  m.satellites = 9;
  m.at = HERE;
  m.altitude_ft = 1234;
  m.mph = mph;
  m.has_course = true;
  m.course_deg = course;
  return m;
}

static LocationModel oldFix(GpsPower power, uint32_t age) {
  LocationModel m = withFix(0, 0, power);
  m.fix = m.has_course = false;
  m.satellites = 0;
  m.fix_age_s = age;
  return m;
}

static LocationModel to(LocationModel m, const char* name, float miles, float deg) {
  m.waypoint = name;
  m.waypoint_miles = miles;
  m.waypoint_deg = deg;
  return m;
}

static LocationState opened(LocationPage page) {
  LocationState s;
  locationOpen(s, page);
  return s;
}

static LocationState press(LocationPage page, const LocationModel& m, const std::string& keys) {
  LocationState s = opened(page);
  for (char k : keys) EXPECT_EQ(LOC_NONE, locationKey(s, m, k));
  return s;
}

static FramebufferDisplay draw(const LocationState& s, const LocationModel& m) {
  FramebufferDisplay d;
  renderLocation(d, s, m);
  return d;
}

static void scene(const std::string& name, const LocationState& s, const LocationModel& m) {
  FramebufferDisplay d = draw(s, m);
  snapshot(d, name.c_str());
  for (int y = 0; y < 14; y++)
    for (int x = 0; x < 128; x++) ASSERT_FALSE(d.lit(x, y)) << name << ": the status bar belongs to the caller";
}

static const std::string ENTER(1, K_ENTER), DOWN(1, K_DOWN), UP(1, K_UP), BACK(1, K_BACK), RIGHT(1, K_RIGHT);

TEST(Location, GpsSnapshots) {
  LocationState s = opened(LOC_GPS);
  scene("gps-missing", s, gps(GPS_MISSING));
  scene("gps-off", s, gps(GPS_OFF));
  scene("gps-off-old-fix", s, oldFix(GPS_OFF, 7300));
  scene("gps-on-no-fix", s, gps(GPS_ON));
  scene("gps-fix", s, withFix(1));
  scene("gps-old-fix", s, oldFix(GPS_ON, 42));
  scene("gps-moving", s, withFix(64.6f, 337));
  scene("gps-active", s, oldFix(GPS_ACTIVE, 590));
  scene("gps-asleep", s, oldFix(GPS_ASLEEP, 250));
  LocationModel m = oldFix(GPS_ASLEEP, UINT32_MAX - 1);
  m.period_s = UINT32_MAX;
  scene("gps-asleep-widest", s, m);
  m = gps(GPS_ON);
  m.enabled = false;
  scene("gps-taking-one-fix", s, m);
  LocationModel active = m;
  active.power = GPS_ACTIVE;   // with a period set, which is not in use now
  EXPECT_TRUE(draw(s, m).same(draw(s, active)));
  m = oldFix(GPS_SWITCHED_OFF, 7300);
  m.hw_switch_off = true;
  scene("gps-switched-off", s, m);
  m = gps(GPS_OFF);
  m.hw_switch_off = true;
  scene("gps-off-and-switched-off", s, m);
  m = withFix(999, 337);
  m.at = { -89123456, -179123456 };
  m.altitude_ft = 29031.7f;
  scene("gps-widest", s, m);
}

TEST(Location, NavSnapshots) {
  LocationState s = opened(LOC_NAV);
  scene("nav-missing", s, gps(GPS_MISSING));
  scene("nav-off", s, gps(GPS_OFF));
  scene("nav-off-old-fix", s, oldFix(GPS_OFF, 7300));
  scene("nav-off-waypoint", s, to(oldFix(GPS_OFF, 7300), "Rafael", 4.56f, 230));
  scene("nav-off-waypoint-never-fixed", s, to(gps(GPS_OFF), "Rafael", 0, 0));
  scene("nav-switched-off-waypoint", s, to(oldFix(GPS_SWITCHED_OFF, 7300), "Rafael", 12450.9f, 157));
  scene("nav-lost-fix-waypoint", s, to(oldFix(GPS_ON, 42), "Rafael", 0.05f, 320));
  scene("nav-asleep-waypoint", s, to(oldFix(GPS_ASLEEP, 250), "Rafael", 4.56f, 230));
  scene("nav-switched-off", s, gps(GPS_SWITCHED_OFF));
  scene("nav-no-fix", s, gps(GPS_ON));
  scene("nav-lost-fix", s, oldFix(GPS_ON, 99 * 86400));
  scene("nav-asleep", s, oldFix(GPS_ASLEEP, 250));
  scene("nav-still", s, withFix(0.6f));
  scene("nav-still-waypoint", s, to(withFix(0), "Rafael", 0.03f, 140));
  scene("nav-slow-waypoint", s, to(withFix(0.7f, 0), "Rafael", 4.56f, 0));
  for (int deg : { 0, 20, 45, 90, 180, 250 }) scene("nav-moving-" + std::to_string(deg), s, withFix(65, deg));
  scene("nav-waypoint-ne", s, to(withFix(65, 10), "Rafael", 4.56f, 50));
  scene("nav-waypoint-se", s, to(withFix(65, 90), "Rafael", 4.56f, 140));
  scene("nav-waypoint-sw", s, to(withFix(12, 230), "Rafael", 0.08f, 205));
  scene("nav-waypoint-nw", s, to(withFix(65, 0), "Rafael", 123.4f, 300));
  scene("nav-waypoint-ahead", s, to(withFix(65, 0), "Rafael", 4.56f, 0));
  scene("nav-waypoint-ahead-diagonal", s, to(withFix(65, 45), "Rafael", 4.56f, 45));
  scene("nav-waypoint-behind", s, to(withFix(65, 0), "Rafael", 4.56f, 180));
  scene("nav-waypoint-long-name", s, to(withFix(65, 270), "Repeater on the mountain top", 4.56f, 270));
  LocationModel m = to(withFix(165, 157), "Rafael", 1234.5f, 247);
  m.waypoint_deg = 157 + 45;
  m.max_mph = 999;
  m.trip_miles = 1234.5f;
  m.altitude_ft = 29031.7f;
  m.satellites = 24;
  scene("nav-waypoint-widest", s, m);
  m.waypoint = NULL;
  scene("nav-widest", s, m);
}

TEST(Location, SheetSnapshots) {
  LocationModel m = withFix(65, 0);
  scene("gps-actions-on", press(LOC_GPS, m, ENTER), m);
  scene("gps-actions-off", press(LOC_GPS, gps(GPS_OFF), ENTER), gps(GPS_OFF));
  scene("gps-actions-missing", press(LOC_GPS, gps(GPS_MISSING), ENTER), gps(GPS_MISSING));
  LocationModel once = gps(GPS_OFF);
  once.one_shot = true;
  scene("gps-actions-one-fix", press(LOC_GPS, once, ENTER), once);

  LocationModel asleep = gps(GPS_ASLEEP);
  asleep.one_shot = true;
  scene("gps-actions-one-fix-asleep", press(LOC_GPS, asleep, ENTER), asleep);
  scene("nav-actions-one-fix", press(LOC_NAV, once, ENTER), once);

  scene("nav-actions", press(LOC_NAV, m, ENTER), m);
  scene("nav-actions-off", press(LOC_NAV, gps(GPS_OFF), ENTER), gps(GPS_OFF));
  m = to(m, "Rafael", 4.56f, 50);
  m.keep_on = true;
  scene("nav-actions-waypoint", press(LOC_NAV, m, ENTER + DOWN), m);
  scene("nav-reset-trip", press(LOC_NAV, m, ENTER + DOWN + DOWN + ENTER), m);
  m = to(gps(GPS_OFF), "Rafael", 4.56f, 50);
  scene("nav-actions-most", press(LOC_NAV, m, ENTER + DOWN + DOWN + DOWN + DOWN), m);
}

// Whatever the directions: the letters are complete, and neither the arrow, the waypoint nor
// the text touches anything
TEST(Location, NothingOnTheRoseOverlaps) {
  LocationState s = opened(LOC_NAV);
  LocationModel still = withFix(0);
  FramebufferDisplay rose = draw(s, still);
  auto near = [](const FramebufferDisplay& d, int x, int y) {
    for (int j = -1; j <= 1; j++)
      for (int i = -1; i <= 1; i++)
        if (y + j < 64 && x + i < 128 && d.lit(x + i, y + j)) return true;
    return false;
  };

  // What surrounds them, without the dot in the middle
  FramebufferDisplay around = rose;
  around.setColor(UIColor::window_bkg);
  around.fillRect(108, 43, 3, 3);

  std::vector<FramebufferDisplay> rings;   // just the waypoint, for each direction
  for (int w = 0; w < 360; w += 3) {
    FramebufferDisplay d = draw(s, to(still, "X", 1, w)), ring;
    int count = 0;
    for (int y = 25; y < 64; y++) {
      for (int x = 91; x < 128; x++) {
        ASSERT_TRUE(!rose.lit(x, y) || d.lit(x, y)) << w;
        if (!d.lit(x, y) || rose.lit(x, y)) continue;
        ASSERT_FALSE(near(rose, x, y)) << w;
        ring.fillRect(x, y, 1, 1);
        count++;
      }
    }
    EXPECT_EQ(12, count) << w;
    rings.push_back(ring);
  }
  for (int a = 0; a < 360; a += 3) {
    for (int w = -3; w < 360; w += 3) {    // -3: no waypoint
      FramebufferDisplay none, d = draw(s, w < 0 ? withFix(65, a) : to(withFix(65, a), "X", 1, w));
      const FramebufferDisplay& ring = w < 0 ? none : rings[w / 3];
      int arrow = 0;
      for (int y = 25; y < 64; y++) {
        for (int x = 91; x < 128; x++) {
          ASSERT_TRUE(d.lit(x, y) || !(around.lit(x, y) || ring.lit(x, y))) << a << " " << w;
          if (!d.lit(x, y) || around.lit(x, y) || ring.lit(x, y)) continue;
          ASSERT_FALSE(near(around, x, y) || near(ring, x, y)) << a << " " << w << " at " << x << "," << y;
          arrow++;
        }
      }
      ASSERT_GE(arrow, w < 0 ? 60 : 24) << a << " " << w;
    }
  }
}

TEST(Location, TextNeverReachesTheRose) {
  LocationState s = opened(LOC_NAV);
  for (int p = GPS_OFF; p <= GPS_ASLEEP; p++) {
    LocationModel m = to(oldFix((GpsPower)p, UINT32_MAX), "X", 12450.9f, 337);
    FramebufferDisplay d = draw(s, m);
    EXPECT_EQ(0, d.oob_writes);
    for (int y = 24; y < 64; y++)
      for (int x = 87; x < 91; x++) ASSERT_FALSE(d.lit(x, y)) << p;
  }
  for (float miles : { 0.05f, 9.99f, 99.9f, 1234.5f, 12450.9f })
    for (float mph : { 0.0f, 9.0f, 165.0f, 999.0f }) {
      LocationModel m = to(withFix(mph, 337), "X", miles, 337);
      m.max_mph = 999;
      m.trip_miles = miles;
      m.altitude_ft = -99999;
      for (int waypoint = 0; waypoint < 2; waypoint++) {
        if (!waypoint) m.waypoint = NULL;
        FramebufferDisplay d = draw(s, m);
        EXPECT_EQ(0, d.oob_writes);
        for (int y = 37; y < 52; y++)
          for (int x = 87; x < 91; x++) ASSERT_FALSE(d.lit(x, y)) << miles << " " << mph;
        for (int y = 25; y < 64; y++)
          for (int x = 98; x < 102; x++) ASSERT_EQ(d.lit(x, y), draw(s, to(withFix(mph, 337), waypoint ? "X" : "", 1, 337)).lit(x, y)) << miles << " " << mph;
      }
    }
}

// ---- Actions and keys ----

typedef std::vector<LocationAction> Actions;

static Actions actions(LocationPage page, const LocationModel& m) {
  LocationAction a[LOC_ACTIONS_MAX];
  uint8_t n = locationActions(page, m, a);
  EXPECT_LE(n, LOC_ACTIONS_MAX);
  return Actions(a, a + n);
}

TEST(Location, GpsActions) {
  for (bool one_shot : { false, true }) {
    for (bool enabled : { false, true }) {
      for (int p = GPS_MISSING; p <= GPS_ASLEEP; p++) {
        LocationModel m = gps((GpsPower)p);
        m.one_shot = one_shot;
        m.enabled = enabled;
        Actions want;
        if (one_shot && (p == GPS_OFF || p == GPS_ASLEEP)) want.push_back(LOC_ACT_ONE_FIX);
        if (p != GPS_MISSING) want.push_back(p != GPS_OFF && enabled ? LOC_ACT_GPS_OFF : LOC_ACT_GPS_ON);
        Actions gps_page = want;
        gps_page.push_back(LOC_ACT_OPEN_NAV);
        EXPECT_EQ(gps_page, actions(LOC_GPS, m)) << p;

        // The same on Navigation, except that only one-fix mode offers to turn it off there
        if (!one_shot && !want.empty() && want[0] == LOC_ACT_GPS_OFF) want.clear();
        want.insert(want.end(), { LOC_ACT_KEEP_ON, LOC_ACT_RESET_TRIP, LOC_ACT_OPEN_GPS });
        EXPECT_EQ(want, actions(LOC_NAV, m)) << p;
      }
    }
  }
}

TEST(Location, WaypointAction) {
  LocationModel m = to(gps(GPS_OFF), "X", 1, 0);
  m.one_shot = true;
  EXPECT_EQ(Actions({ LOC_ACT_ONE_FIX, LOC_ACT_GPS_ON, LOC_ACT_KEEP_ON, LOC_ACT_CLEAR_WAYPOINT, LOC_ACT_RESET_TRIP, LOC_ACT_OPEN_GPS }),
            actions(LOC_NAV, m));   // LOC_ACTIONS_MAX
}

TEST(Location, EveryKeyLeadsToTheActions) {
  LocationModel m = to(withFix(65, 0), "X", 1, 0);
  for (LocationPage p : { LOC_GPS, LOC_NAV }) {
    FramebufferDisplay sheet = draw(press(p, m, ENTER), m);
    for (char k : { K_ENTER, K_UP, K_DOWN, K_LEFT, K_RIGHT }) {
      LocationState s = opened(p);
      EXPECT_EQ(LOC_NONE, locationKey(s, m, k));
      EXPECT_TRUE(s.sheet);
      EXPECT_TRUE(draw(s, m).same(sheet));   // with the first action selected
      EXPECT_EQ(LOC_NONE, locationKey(s, m, K_BACK));   // up one level
      EXPECT_FALSE(s.sheet);
      EXPECT_EQ(LOC_EXIT, locationKey(s, m, K_BACK));
    }
  }
}

TEST(Location, NoTimeToGoFromANoiseCourse) {
  LocationState s = opened(LOC_NAV);
  LocationModel slow = to(withFix(mphFromMilliknots(600), 0), "X", 1, 0);   // 0.6 knots, course 0 and right on it
  LocationModel unknown = slow;
  unknown.has_course = false;
  EXPECT_TRUE(draw(s, slow).same(draw(s, unknown)));   // both "1.00mi N"
  slow.mph = unknown.mph = 3;
  EXPECT_FALSE(draw(s, slow).same(draw(s, unknown)));
}

TEST(Location, SatellitesOnlyWithAFix) {
  for (LocationPage p : { LOC_GPS, LOC_NAV })
    for (LocationModel m : { gps(GPS_ON), oldFix(GPS_ON, 42), to(oldFix(GPS_ON, 42), "X", 1, 0) }) {
      LocationModel more = m;
      more.satellites = 9;
      EXPECT_TRUE(draw(opened(p), m).same(draw(opened(p), more)));
    }
}

TEST(Location, SwitchingPages) {
  LocationModel m = withFix();
  LocationState s = press(LOC_GPS, m, ENTER + DOWN + ENTER);
  EXPECT_EQ(LOC_NAV, s.page);
  EXPECT_FALSE(s.sheet);
  EXPECT_EQ(LOC_NONE, locationKey(s, m, K_BACK));   // to the page it was opened from
  EXPECT_EQ(LOC_GPS, s.page);
  EXPECT_EQ(LOC_EXIT, locationKey(s, m, K_BACK));

  // There and back through the actions does not pile up
  s = press(LOC_NAV, m, ENTER + DOWN + DOWN + ENTER);
  EXPECT_EQ(LOC_GPS, s.page);
  for (char k : ENTER + DOWN + ENTER) locationKey(s, m, k);
  EXPECT_EQ(LOC_NAV, s.page);
  EXPECT_EQ(LOC_EXIT, locationKey(s, m, K_BACK));
}

TEST(Location, WhatTheActionsReturn) {
  LocationModel m = to(withFix(), "X", 1, 0);
  LocationState s = press(LOC_NAV, m, ENTER);
  EXPECT_EQ(LOC_TOGGLE_KEEP_ON, locationKey(s, m, K_ENTER));
  EXPECT_TRUE(s.sheet);   // shows the new state
  locationKey(s, m, K_DOWN);
  EXPECT_EQ(LOC_CLEAR_WAYPOINT, locationKey(s, m, K_ENTER));
  EXPECT_FALSE(s.sheet);

  s = press(LOC_GPS, m, ENTER);
  EXPECT_EQ(LOC_GPS_OFF, locationKey(s, m, K_ENTER));
  EXPECT_FALSE(s.sheet);
  m = gps(GPS_OFF);
  s = press(LOC_NAV, m, ENTER);
  EXPECT_EQ(LOC_GPS_ON, locationKey(s, m, K_ENTER));
  m.one_shot = true;
  s = press(LOC_GPS, m, ENTER);
  EXPECT_EQ(LOC_ONE_FIX, locationKey(s, m, K_ENTER));
}

TEST(Location, ResetTripAsksFirst) {
  LocationModel m = withFix();
  LocationState s = press(LOC_NAV, m, ENTER + DOWN + ENTER);
  EXPECT_TRUE(s.confirming);
  EXPECT_EQ(LOC_NONE, locationKey(s, m, K_ENTER));   // No is the default
  EXPECT_FALSE(s.confirming);
  EXPECT_TRUE(s.sheet);
  EXPECT_EQ(LOC_NONE, locationKey(s, m, K_ENTER));
  EXPECT_EQ(LOC_NONE, locationKey(s, m, K_BACK));
  EXPECT_TRUE(s.sheet && !s.confirming);
  locationKey(s, m, K_ENTER);
  locationKey(s, m, K_RIGHT);
  EXPECT_EQ(LOC_RESET_TRIP, locationKey(s, m, K_ENTER));
  EXPECT_FALSE(s.sheet || s.confirming);
}

TEST(Location, ActionsThatChangeWhileOpen) {
  // The GPS is turned off from somewhere else: "Turn GPS on" appears above the selected row
  LocationModel on = withFix(), off = gps(GPS_OFF);
  LocationState s = press(LOC_NAV, on, ENTER + DOWN);
  EXPECT_EQ(LOC_CHANGED, locationKey(s, off, K_ENTER));   // it was not on screen yet
  EXPECT_FALSE(s.confirming);
  EXPECT_TRUE(locationSync(s, off));
  EXPECT_EQ(LOC_NONE, locationKey(s, off, K_ENTER));   // still on "Reset trip"
  EXPECT_TRUE(s.confirming);

  s = press(LOC_NAV, off, ENTER);                      // and the selected one goes away
  EXPECT_FALSE(locationSync(s, on));
  EXPECT_TRUE(locationSync(s, on));
  EXPECT_EQ(LOC_TOGGLE_KEEP_ON, locationKey(s, on, K_ENTER));

  // Replaced in place: "Get one fix now" must not turn into "Turn GPS off" under the finger
  LocationModel asleep = gps(GPS_ASLEEP), active = gps(GPS_ACTIVE);
  asleep.one_shot = active.one_shot = true;
  s = press(LOC_GPS, asleep, ENTER);
  EXPECT_EQ(LOC_CHANGED, locationKey(s, active, K_ENTER));
  EXPECT_TRUE(s.sheet);
}
