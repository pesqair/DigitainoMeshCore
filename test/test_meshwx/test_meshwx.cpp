#include <gtest/gtest.h>
#include <string.h>
#include <string>
#include <vector>
#include "helpers/meshwx/MeshWX.h"
#include "helpers/meshwx/MeshWXTables.h"

using namespace meshwx;

// Vectors from docs/meshwx_v5_vectors.json in the meshwx repo.
static std::vector<uint8_t> hex(const char* s) {
  std::vector<uint8_t> out;
  for (size_t i = 0; s[i] && s[i + 1]; i += 2) {
    char b[3] = { s[i], s[i + 1], 0 };
    out.push_back((uint8_t)strtol(b, NULL, 16));
  }
  return out;
}

static const char* SVR_POLYGON =
  "117a4c1003232a00c913c70183043c0630a804a80cf15a0068011affd2001affa6ffc4ffa2febe0042ff02aad10001aac50101";
static const char* SVR_ISSUED =
  "1c7a4c1203232a00c913c70183043c0630a804a80cf15a0068011affd2001affa6ffc4ffa2febe0042ff02aad10001aac501011500";
static const char* UPCOMING_WATCH =
  "217a4c160a230800bc26c701010000022abf00042acd00022013400b";
static const char* WINTER_ZONES = "127a4c1018230700d417c701010000022abf00042ac80001";
static const char* CANCEL = "137a4c2103232a00";
static const char* DIGEST = "147a4c309c13c701070303232a002d0018230700380403232b001400";
static const char* OBS =
  "157a4c409513c70103ca005848730c150a5c3b075c0354460100000a5fff00d0038080daff00ffffff00";
static const char* OBS_AGES =
  "1d7a4c419513c70103ca005848730c150a5c3b075c0354460100000a5fff00d0038080daff00ffffff00200b";
static const char* FC_PERIODS =
  "167a4c5066002413c70101077f491482715d7f2813827f481e13815a7f3c58947f451402e2567f0a01027f41ff0000";
static const char* FC_DAYS =
  "1a7a4c5067006013c7010007664d000082644e000182634c1e1382624a0a0271624b000161634b0a02825f4a140372";
static const char* NOT_AVAIL = "197a4c706601";
static const char* REQ_DIGEST = "011d0490010203040506600bac6a3e64";
static const char* REQ_FORECAST_AT = "031d0490010203040506c40bac6a3e662033352e3638372c2d3130352e393338";

TEST(MeshWX, Header) {
  auto d = hex(SVR_POLYGON);
  Header h;
  ASSERT_TRUE(decodeHeader(d.data(), d.size(), h));
  EXPECT_EQ(17, h.seq);
  EXPECT_EQ(19578, h.bot);
  EXPECT_EQ(TYPE_WARNING, h.type);
  EXPECT_EQ(0, h.flags);
  EXPECT_FALSE(decodeHeader(d.data(), 3, h));
}

TEST(MeshWX, Observations) {
  auto d = hex(OBS);
  Obs o;
  ASSERT_TRUE(decodeObs(d.data(), d.size(), o));
  EXPECT_EQ(29823893u, o.ts_min);
  ASSERT_EQ(3, o.count);
  const ObsStation& a = o.st[0];
  EXPECT_EQ(202, a.station);
  EXPECT_EQ(88, a.temp_f);
  EXPECT_EQ(72, a.dewpoint_f);
  EXPECT_STREQ("SSE", compassLabel(a.wind_dir));
  EXPECT_EQ(3, a.sky);
  EXPECT_EQ(12, a.wind_mph);
  EXPECT_EQ(21, a.gust_mph);
  EXPECT_EQ(10, a.vis_mi);
  EXPECT_EQ(92, a.pressure);   // 29.92 inHg
  EXPECT_EQ(59, a.humidity);
  EXPECT_EQ(7, a.feels_delta_f);
  EXPECT_EQ(-1, a.age_min);
  EXPECT_EQ(U8_UNKNOWN, o.st[1].humidity);
  EXPECT_EQ(TEMP_UNKNOWN, o.st[2].temp_f);
  EXPECT_EQ(TEMP_UNKNOWN, o.st[2].dewpoint_f);
  EXPECT_EQ(U8_UNKNOWN, o.st[2].wind_mph);
  EXPECT_EQ(U8_UNKNOWN, o.st[2].vis_mi);
  EXPECT_EQ(U8_UNKNOWN, o.st[2].pressure);
  EXPECT_STREQ("WNW", compassLabel(o.st[2].wind_dir));
  // truncated station records
  EXPECT_FALSE(decodeObs(d.data(), d.size() - 1, o));
}

TEST(MeshWX, ObservationAges) {
  auto d = hex(OBS_AGES);
  Obs o;
  ASSERT_TRUE(decodeObs(d.data(), d.size(), o));
  ASSERT_EQ(3, o.count);
  EXPECT_EQ(0, o.st[0].age_min);
  EXPECT_EQ(20, o.st[1].age_min);
  EXPECT_EQ(110, o.st[2].age_min);
}

TEST(MeshWX, ForecastDays) {
  auto d = hex(FC_DAYS);
  Forecast f;
  ASSERT_TRUE(decodeForecast(d.data(), d.size(), f));
  EXPECT_EQ(103, f.point);
  EXPECT_EQ(29823840u, f.issued_min);
  EXPECT_EQ(0, f.first);
  ASSERT_EQ(7, f.count);
  EXPECT_EQ(102, f.p[0].high_f);
  EXPECT_EQ(77, f.p[0].low_f);
  EXPECT_EQ(0, f.p[0].pop);
  EXPECT_EQ(30, f.p[2].pop);
  EXPECT_EQ(3, f.p[2].cond & 0x0F);
  EXPECT_TRUE(f.p[2].cond & 0x10);   // thunder
  EXPECT_STREQ("S", compassLabel(f.p[2].wind >> 4));
  EXPECT_EQ(10, (f.p[2].wind & 0x0F) * 5);
}

TEST(MeshWX, ForecastPeriods) {
  auto d = hex(FC_PERIODS);
  Forecast f;
  ASSERT_TRUE(decodeForecast(d.data(), d.size(), f));
  EXPECT_EQ(102, f.point);
  EXPECT_EQ(1, f.first);
  ASSERT_EQ(7, f.count);
  EXPECT_EQ(FC_TEMP_UNKNOWN, f.p[0].high_f);
  EXPECT_EQ(73, f.p[0].low_f);
  EXPECT_TRUE(f.p[0].cond & 0x80);   // fog
  EXPECT_EQ(93, f.p[1].high_f);
  EXPECT_TRUE(f.p[3].cond & 0x40);   // windy
  EXPECT_EQ(U8_UNKNOWN, f.p[6].pop);
}

TEST(MeshWX, WarningPolygonAndCounties) {
  auto d = hex(SVR_POLYGON);
  Warning w;
  ASSERT_TRUE(decodeWarning(d.data(), d.size(), w));
  EXPECT_EQ(3, w.event);
  EXPECT_EQ(35, w.office);
  EXPECT_EQ(42, w.etn);
  EXPECT_EQ(29823945u, w.expires_min);
  EXPECT_EQ(2, w.tornadoTag());
  EXPECT_EQ(4, w.hail_qin);
  EXPECT_EQ(60, w.wind_mph);
  ASSERT_EQ(6, w.poly_n);
  EXPECT_EQ(305200, w.poly_lat[0]);
  EXPECT_EQ(-979800, w.poly_lon[0]);
  EXPECT_EQ(306100, w.poly_lat[1]);
  EXPECT_EQ(-976200, w.poly_lon[1]);
  EXPECT_EQ(302800, w.poly_lat[5]);
  EXPECT_EQ(-980400, w.poly_lon[5]);
  ASSERT_EQ(2, w.run_n);
  EXPECT_EQ(42, w.runs[1].state);
  EXPECT_TRUE(w.runs[1].county);
  EXPECT_EQ(453, w.runs[1].start);
  EXPECT_EQ(1, w.runs[1].run);
  EXPECT_EQ(0u, w.issued_min);
  EXPECT_EQ(0u, w.begins_min);

  EXPECT_TRUE(polygonContains(w, 303500, -977500));    // inside, near Austin
  EXPECT_FALSE(polygonContains(w, 307000, -977500));   // north of it
  EXPECT_FALSE(polygonContains(w, 303000, -972000));   // east of it
  EXPECT_TRUE(runsContain(w, 42, true, 453));
  EXPECT_FALSE(runsContain(w, 42, false, 453));
  EXPECT_FALSE(runsContain(w, 42, true, 454));
}

TEST(MeshWX, WarningIssuedAndStart) {
  auto d = hex(SVR_ISSUED);
  Warning w;
  ASSERT_TRUE(decodeWarning(d.data(), d.size(), w));
  EXPECT_EQ(29823924u, w.issued_min);
  EXPECT_EQ(0u, w.begins_min);

  d = hex(UPCOMING_WATCH);
  ASSERT_TRUE(decodeWarning(d.data(), d.size(), w));
  EXPECT_EQ(10, w.event);
  EXPECT_EQ(0, w.poly_n);
  EXPECT_EQ(29823900u, w.issued_min);
  EXPECT_EQ(29825916u, w.begins_min);
}

TEST(MeshWX, WarningZones) {
  auto d = hex(WINTER_ZONES);
  Warning w;
  ASSERT_TRUE(decodeWarning(d.data(), d.size(), w));
  EXPECT_EQ(24, w.event);
  ASSERT_EQ(2, w.run_n);
  EXPECT_TRUE(runsContain(w, 42, false, 191));
  EXPECT_TRUE(runsContain(w, 42, false, 192));
  EXPECT_TRUE(runsContain(w, 42, false, 194));
  EXPECT_FALSE(runsContain(w, 42, false, 195));
  EXPECT_TRUE(runsContain(w, 42, false, 200));
  EXPECT_FALSE(polygonContains(w, 303500, -977500));
  EXPECT_FALSE(decodeWarning(d.data(), d.size() - 1, w));   // area runs cut short
}

TEST(MeshWX, CancelDigestNotAvailable) {
  auto d = hex(CANCEL);
  Cancel c;
  ASSERT_TRUE(decodeCancel(d.data(), d.size(), c));
  EXPECT_EQ(3, c.event);
  EXPECT_EQ(35, c.office);
  EXPECT_EQ(42, c.etn);
  EXPECT_EQ(1, c.reason);

  d = hex(DIGEST);
  Digest g;
  ASSERT_TRUE(decodeDigest(d.data(), d.size(), g));
  EXPECT_EQ(29823900u, g.now_min);
  EXPECT_EQ(7, g.feed_health);
  ASSERT_EQ(3, g.count);
  EXPECT_EQ(29823945u, g.e[0].expires_min);
  EXPECT_EQ(24, g.e[1].event);
  EXPECT_EQ(29824980u, g.e[1].expires_min);
  EXPECT_EQ(43, g.e[2].etn);

  d = hex(NOT_AVAIL);
  NotAvailable n;
  ASSERT_TRUE(decodeNotAvailable(d.data(), d.size(), n));
  EXPECT_EQ('f', n.letter);
  EXPECT_EQ(REASON_UNKNOWN_LOCATION, n.reason);
}

TEST(MeshWX, EncodeRequest) {
  const uint8_t sender[6] = { 1, 2, 3, 4, 5, 6 };
  uint8_t buf[64];
  int n = encodeRequest(buf, sizeof(buf), 1, 1053, sender, 1789660000, ">d");
  auto want = hex(REQ_DIGEST);
  ASSERT_EQ((int)want.size(), n);
  EXPECT_EQ(0, memcmp(want.data(), buf, n));

  n = encodeRequest(buf, sizeof(buf), 3, 1053, sender, 1789660100, ">f 35.687,-105.938");
  want = hex(REQ_FORECAST_AT);
  ASSERT_EQ((int)want.size(), n);
  EXPECT_EQ(0, memcmp(want.data(), buf, n));

  EXPECT_EQ(-1, encodeRequest(buf, sizeof(buf), 1, 1053, sender, 0, "d"));   // no '>'
  EXPECT_EQ(-1, encodeRequest(buf, 15, 1, 1053, sender, 0, ">d"));          // no room
  EXPECT_EQ(-1, encodeRequest(buf, sizeof(buf), 1, 1053, sender, 0,
                              ">0123456789012345678901234567890123456789"));   // 41 bytes
}

TEST(MeshWXTables, Stations) {
  char icao[5];
  ASSERT_TRUE(stationIcao(202, icao));
  EXPECT_STREQ("KAUS", icao);
  ASSERT_TRUE(stationIcao(2230, icao));
  EXPECT_STREQ("SPA", icao);
  EXPECT_FALSE(stationIcao(STATION_COUNT, icao));
  EXPECT_EQ(202, findStation("kaus"));
  EXPECT_EQ(2230, findStation("SPA"));
  EXPECT_EQ(-1, findStation("KAU"));
  EXPECT_EQ(-1, findStation("ZZZZ"));

  float d = -1;
  EXPECT_EQ(202, nearestStation(30.19f, -97.67f, &d));
  EXPECT_LT(d, 2.0f);
  EXPECT_EQ(194, nearestStation(30.27f, -97.74f));   // KATT, Camp Mabry
}

TEST(MeshWXTables, StationPicker) {
  char opts[40];
  int n = stationNextChars("KAUS", 0, opts, sizeof(opts));
  ASSERT_GT(n, 1);
  for (int i = 1; i < n; i++) EXPECT_LT(opts[i - 1], opts[i]);   // ascending, no repeats
  EXPECT_NE(nullptr, memchr(opts, 'K', n));
  EXPECT_NE(nullptr, memchr(opts, 'S', n));

  n = stationNextChars("KAUS", 3, opts, sizeof(opts));   // KAU?
  EXPECT_NE(nullptr, memchr(opts, 'S', n));
  for (int i = 0; i < n; i++) {
    char code[5] = { 'K', 'A', 'U', opts[i], 0 };
    EXPECT_GE(findStation(code), 0) << code;
  }

  n = stationNextChars("SPA", 3, opts, sizeof(opts));    // "SPA" ends after three letters
  ASSERT_GE(n, 1);
  EXPECT_EQ(0, opts[0]);
}

TEST(MeshWXTables, ZonesAndCounties) {
  Ugc u;
  char code[7];
  ASSERT_TRUE(nearestUgc(30.27f, -97.74f, false, u));
  formatUgc(u, code);
  EXPECT_STREQ("TXZ192", code);
  ASSERT_TRUE(nearestUgc(30.27f, -97.74f, true, u));
  formatUgc(u, code);
  EXPECT_STREQ("TXC453", code);

  ASSERT_TRUE(nearestUgc(61.2f, -149.9f, true, u));
  formatUgc(u, code);
  EXPECT_STREQ("AKC020", code);   // Anchorage

  // Adak, on the other side of Alaska's antimeridian-spanning box
  ASSERT_TRUE(nearestUgc(51.88f, -176.65f, true, u));
  formatUgc(u, code);
  EXPECT_STREQ("AKC016", code);

  // Near a state line the runner-up is kept as well
  Ugc two[2];
  int n = nearbyUgcs(40.71f, -74.0f, false, two);
  ASSERT_GE(n, 1);
}

TEST(MeshWXTables, Names) {
  EXPECT_STREQ("TX", stateCode(42));
  EXPECT_STREQ("EWX", officeCode(35));
  EXPECT_STREQ("TORNADO WRN", eventShortName(1));
  EXPECT_EQ('W', eventSignificance(1));
  EXPECT_EQ('A', eventSignificance(2));
  EXPECT_EQ('Y', eventSignificance(9));
  EXPECT_EQ('S', eventSignificance(76));
  EXPECT_EQ('?', eventSignificance(0));
  EXPECT_EQ('?', eventSignificance(200));
  EXPECT_STREQ("WX EVENT", eventShortName(0));
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
